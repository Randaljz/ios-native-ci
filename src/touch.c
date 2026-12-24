/* Clean-room touch core: coordinate conversion and the per-pointer
   tracking state machine. Pure C with no ObjC dependency so it can be
   unit-tested on any host (tests/touch_host_test.c) and reused by a
   future Android/JNI shim unchanged. No Apple code. */
#include "ina_touch.h"
#include <math.h>
#include <string.h>

int ina_rect_contains_point(InaRect rect, InaPoint point) {
    if (!(rect.size.width > 0) || !(rect.size.height > 0)) return 0;
    return point.x >= rect.origin.x &&
           point.x < rect.origin.x + rect.size.width &&
           point.y >= rect.origin.y &&
           point.y < rect.origin.y + rect.size.height;
}

static int phase_valid(int phase) {
    return phase >= INA_TOUCH_PHASE_BEGAN &&
           phase <= INA_TOUCH_PHASE_CANCELLED;
}

int ina_touch_event_from_normalized(InaTouchEvent *out, int phase,
                                    int64_t pointer_id, double nx, double ny,
                                    double window_w_pt, double window_h_pt,
                                    double timestamp) {
    if (!out || !phase_valid(phase)) return 0;
    if (!isfinite(nx) || !isfinite(ny) || !isfinite(timestamp)) return 0;
    if (!(window_w_pt > 0) || !(window_h_pt > 0)) return 0;
    out->pointer_id = pointer_id;
    out->phase = phase;
    out->x = nx * window_w_pt;
    out->y = ny * window_h_pt;
    out->timestamp = timestamp;
    out->pressure = 0;
    return 1;
}

int ina_touch_event_from_pixels(InaTouchEvent *out, int phase,
                                int64_t pointer_id, double px, double py,
                                double surface_w_px, double surface_h_px,
                                double window_w_pt, double window_h_pt,
                                double timestamp) {
    if (!out || !phase_valid(phase)) return 0;
    if (!isfinite(px) || !isfinite(py) || !isfinite(timestamp)) return 0;
    if (!(surface_w_px > 0) || !(surface_h_px > 0)) return 0;
    if (!(window_w_pt > 0) || !(window_h_pt > 0)) return 0;
    out->pointer_id = pointer_id;
    out->phase = phase;
    out->x = px * window_w_pt / surface_w_px;
    out->y = py * window_h_pt / surface_h_px;
    out->timestamp = timestamp;
    out->pressure = 0;
    return 1;
}

void ina_touch_state_init(InaTouchState *state) {
    if (state) memset(state, 0, sizeof(*state));
}

InaTouchTrack *ina_touch_state_find(InaTouchState *state, int64_t pointer_id) {
    if (!state) return NULL;
    for (int i = 0; i < INA_TOUCH_MAX_POINTERS; i++)
        if (state->tracks[i].active &&
            state->tracks[i].pointer_id == pointer_id)
            return &state->tracks[i];
    return NULL;
}

int ina_touch_state_active_count(const InaTouchState *state) {
    int n = 0;
    if (!state) return 0;
    for (int i = 0; i < INA_TOUCH_MAX_POINTERS; i++)
        if (state->tracks[i].active) n++;
    return n;
}

int ina_touch_state_begin(InaTouchState *state, const InaTouchEvent *event,
                          void *target, int inside, long tap_count,
                          InaTouchTrack *snapshot) {
    if (!state || !event || event->phase != INA_TOUCH_PHASE_BEGAN)
        return INA_TOUCH_IGNORED;
    if (ina_touch_state_find(state, event->pointer_id))
        return INA_TOUCH_IGNORED; /* duplicate DOWN for a live contact */
    for (int i = 0; i < INA_TOUCH_MAX_POINTERS; i++) {
        InaTouchTrack *t = &state->tracks[i];
        if (t->active) continue;
        memset(t, 0, sizeof(*t));
        t->active = 1;
        t->pointer_id = event->pointer_id;
        t->target = target;
        t->start = t->previous = t->current =
            (InaPoint){event->x, event->y};
        t->start_time = t->timestamp = event->timestamp;
        t->inside = inside ? 1 : 0;
        t->tap_count = tap_count > 0 ? tap_count : 1;
        if (snapshot) *snapshot = *t;
        return INA_TOUCH_BEGAN;
    }
    return INA_TOUCH_IGNORED; /* all pointer slots busy */
}

int ina_touch_state_update(InaTouchState *state, const InaTouchEvent *event,
                           int inside, InaTouchTrack *snapshot) {
    if (!state || !event) return INA_TOUCH_IGNORED;
    if (event->phase != INA_TOUCH_PHASE_MOVED &&
        event->phase != INA_TOUCH_PHASE_STATIONARY &&
        event->phase != INA_TOUCH_PHASE_ENDED &&
        event->phase != INA_TOUCH_PHASE_CANCELLED)
        return INA_TOUCH_IGNORED;
    InaTouchTrack *t = ina_touch_state_find(state, event->pointer_id);
    if (!t) return INA_TOUCH_IGNORED; /* move/up/cancel without a down */
    t->previous = t->current;
    t->current = (InaPoint){event->x, event->y};
    t->timestamp = event->timestamp;
    t->inside = inside ? 1 : 0;
    int outcome;
    if (event->phase == INA_TOUCH_PHASE_ENDED)
        outcome = t->inside ? INA_TOUCH_ENDED_INSIDE
                            : INA_TOUCH_ENDED_OUTSIDE;
    else if (event->phase == INA_TOUCH_PHASE_CANCELLED)
        outcome = INA_TOUCH_CANCELLED;
    else
        outcome = INA_TOUCH_MOVED;
    if (snapshot) *snapshot = *t;
    if (outcome != INA_TOUCH_MOVED) {
        t->active = 0;
        t->target = NULL;
    }
    return outcome;
}
