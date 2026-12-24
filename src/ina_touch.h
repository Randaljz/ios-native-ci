/* Clean-room input/touch interface: the boundary an Android (or any
   host) layer talks to. No Apple code; phase/control-event numbering
   follows the public UIKit API surface our runtime implements.

   Coordinate contract (read this before wiring a host):
   - InaTouchEvent.x/y are *window points*: logical units, origin at
     the window's top-left, x right, y down. The default window is
     440x956 points. Points are NOT device pixels.
   - Normalized input is a fraction of the window size: (0,0) is the
     window's top-left corner, (1,1) its bottom-right. Values outside
     0..1 are accepted (a finger can drag outside the window) as long
     as they are finite.
   - Pixel input is in host surface pixels plus that surface's size in
     pixels; conversion is x_pt = x_px * window_w_pt / surface_w_px.
     This is density-independent: the host only reports its surface
     size, never a guessed scale factor.
   - pointer_id identifies one contact for its whole lifetime
     (Android MotionEvent pointerId). Reusing an id that is still down
     is ignored; move/up/cancel for an unknown id are ignored.
   - timestamp is seconds on any monotonic clock (Android
     MotionEvent.eventTime / 1000). Pass 0 to let the runtime stamp
     arrival time; explicit timestamps make double-tap detection
     deterministic in tests.
   - Dispatch is main-thread only, like UIKit. The Android layer must
     post MotionEvents to the thread that owns the window. */
#ifndef INA_TOUCH_H
#define INA_TOUCH_H
#include "ina_ui.h"
#include <stdint.h>

/* UITouchPhase numbering (public API) */
enum {
    INA_TOUCH_PHASE_BEGAN = 0,
    INA_TOUCH_PHASE_MOVED = 1,
    INA_TOUCH_PHASE_STATIONARY = 2,
    INA_TOUCH_PHASE_ENDED = 3,
    INA_TOUCH_PHASE_CANCELLED = 4
};

/* UIControlEvents bits (public API numbering) */
enum {
    INA_CONTROL_EVENT_TOUCH_DOWN = 1 << 0,
    INA_CONTROL_EVENT_TOUCH_DOWN_REPEAT = 1 << 1,
    INA_CONTROL_EVENT_TOUCH_DRAG_INSIDE = 1 << 2,
    INA_CONTROL_EVENT_TOUCH_DRAG_OUTSIDE = 1 << 3,
    INA_CONTROL_EVENT_TOUCH_DRAG_ENTER = 1 << 4,
    INA_CONTROL_EVENT_TOUCH_DRAG_EXIT = 1 << 5,
    INA_CONTROL_EVENT_TOUCH_UP_INSIDE = 1 << 6,
    INA_CONTROL_EVENT_TOUCH_UP_OUTSIDE = 1 << 7,
    INA_CONTROL_EVENT_TOUCH_CANCEL = 1 << 8,
    INA_CONTROL_EVENT_VALUE_CHANGED = 1 << 12,
    INA_CONTROL_EVENT_PRIMARY_ACTION = 1 << 13,
    INA_CONTROL_EVENT_ALL_TOUCH = 0x0fff,
    INA_CONTROL_EVENT_ALL_EVENTS = 0xffffffffu
};

/* UIControlState bits (public API numbering) */
enum {
    INA_CONTROL_STATE_NORMAL = 0,
    INA_CONTROL_STATE_HIGHLIGHTED = 1 << 0,
    INA_CONTROL_STATE_DISABLED = 1 << 1,
    INA_CONTROL_STATE_SELECTED = 1 << 2
};

typedef struct {
    int64_t pointer_id;
    int phase;          /* INA_TOUCH_PHASE_* */
    double x, y;        /* window points, origin top-left */
    double timestamp;   /* monotonic seconds, 0 = stamp on arrival */
    double pressure;    /* 0..1, 0 = unknown (reported as force 0) */
} InaTouchEvent;

/* ---- pure helpers (src/touch.c, host-testable without ObjC) ---- */

/* Half-open containment: [origin, origin+size). A point exactly on the
   right/bottom edge is outside; an empty rect contains nothing. This
   matches CGRectContainsPoint and keeps adjacent rects unambiguous. */
int ina_rect_contains_point(InaRect rect, InaPoint point);

/* Fill *out from normalized coordinates. Returns 1 on success, 0 if
   any input is non-finite or the window size is not positive. */
int ina_touch_event_from_normalized(InaTouchEvent *out, int phase,
                                    int64_t pointer_id, double nx, double ny,
                                    double window_w_pt, double window_h_pt,
                                    double timestamp);
/* Fill *out from host surface pixels. Same validation, plus the
   surface size must be positive. */
int ina_touch_event_from_pixels(InaTouchEvent *out, int phase,
                                int64_t pointer_id, double px, double py,
                                double surface_w_px, double surface_h_px,
                                double window_w_pt, double window_h_pt,
                                double timestamp);

/* ---- per-pointer tracking state machine (src/touch.c) ----
   The target captured at BEGAN keeps receiving MOVED/ENDED/CANCELLED
   even when the finger leaves it (UIKit semantics); `inside` is
   recomputed by the caller against the target's current frame. */
#define INA_TOUCH_MAX_POINTERS 10

typedef struct {
    int active;
    int64_t pointer_id;
    void *target; /* hit view captured at BEGAN, opaque here */
    InaPoint start;
    InaPoint previous;
    InaPoint current;
    double start_time;
    double timestamp;
    int inside; /* current point inside target, as last reported */
    long tap_count;
} InaTouchTrack;

typedef struct {
    InaTouchTrack tracks[INA_TOUCH_MAX_POINTERS];
} InaTouchState;

enum {
    INA_TOUCH_IGNORED = 0,     /* unknown/duplicate id, or table full */
    INA_TOUCH_BEGAN = 1,
    INA_TOUCH_MOVED = 2,
    INA_TOUCH_ENDED_INSIDE = 3,
    INA_TOUCH_ENDED_OUTSIDE = 4,
    INA_TOUCH_CANCELLED = 5
};

void ina_touch_state_init(InaTouchState *state);
InaTouchTrack *ina_touch_state_find(InaTouchState *state, int64_t pointer_id);
int ina_touch_state_active_count(const InaTouchState *state);
/* Begin tracking. INA_TOUCH_IGNORED if the id is already down or all
   slots are busy. On success *snapshot (if non-NULL) copies the track. */
int ina_touch_state_begin(InaTouchState *state, const InaTouchEvent *event,
                          void *target, int inside, long tap_count,
                          InaTouchTrack *snapshot);
/* Apply MOVED/ENDED/CANCELLED. ENDED/CANCELLED deactivate the track;
   *snapshot (if non-NULL) still receives its final state, including
   the captured target and the inside flag for this event. */
int ina_touch_state_update(InaTouchState *state, const InaTouchEvent *event,
                           int inside, InaTouchTrack *snapshot);

/* ---- dispatch into a window (src/uikit.c) ----
   Returns 1 if the event was consumed (a view was hit on BEGAN, or an
   active track handled MOVED/ENDED/CANCELLED), 0 if ignored. */
int ina_dispatch_touch(void *window, const InaTouchEvent *event);
int ina_dispatch_touch_normalized(void *window, int phase, int64_t pointer_id,
                                  double nx, double ny, double timestamp);
int ina_dispatch_touch_pixels(void *window, int phase, int64_t pointer_id,
                              double px, double py, double surface_w_px,
                              double surface_h_px, double timestamp);
/* Cancel every active pointer without firing actions (host pause /
   ACTION_CANCEL for the whole gesture). Returns how many were active. */
int ina_dispatch_touch_cancel_all(void *window);
/* Compatibility tap: BEGAN+ENDED at one point in window points. */
int ina_simulate_tap(void *window, double x, double y);

#endif
