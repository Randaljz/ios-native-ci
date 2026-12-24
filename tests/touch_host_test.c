/* Host-side unit test for the pure touch core (src/touch.c): runs on
   any architecture, no guest/ObjC involved. The guest proof that a tap
   on a button fires and a tap outside does not is guest/touch.m,
   executed natively on arm64 CI. */
#include "../src/ina_touch.h"
#include <math.h>
#include <stdio.h>

static int failures;
static void check(int cond, const char *what) {
    printf("%s %s\n", cond ? "ok  " : "FAIL", what);
    if (!cond) failures++;
}
static int near(double a, double b) { return fabs(a - b) < 1e-9; }

int main(void) {
    /* rect containment: half-open, empty contains nothing */
    InaRect r = {{110, 240}, {220, 56}};
    check(ina_rect_contains_point(r, (InaPoint){110, 240}), "rect top-left inside");
    check(ina_rect_contains_point(r, (InaPoint){329.5, 295.5}), "rect near bottom-right inside");
    check(!ina_rect_contains_point(r, (InaPoint){330, 268}), "rect right edge outside");
    check(!ina_rect_contains_point(r, (InaPoint){220, 296}), "rect bottom edge outside");
    check(!ina_rect_contains_point(r, (InaPoint){109.9, 268}), "rect left of origin outside");
    check(!ina_rect_contains_point((InaRect){{0, 0}, {0, 10}}, (InaPoint){0, 5}),
          "empty rect contains nothing");

    /* normalized -> points (440x956 window) */
    InaTouchEvent ev;
    check(ina_touch_event_from_normalized(&ev, INA_TOUCH_PHASE_BEGAN, 7,
                                          0.5, 0.25, 440, 956, 1.5),
          "normalized conversion ok");
    check(ev.pointer_id == 7 && near(ev.x, 220) && near(ev.y, 239) &&
          near(ev.timestamp, 1.5), "normalized 0.5,0.25 -> 220,239pt");
    check(ina_touch_event_from_normalized(&ev, INA_TOUCH_PHASE_MOVED, 7,
                                          1.2, -0.1, 440, 956, 0),
          "normalized outside 0..1 accepted (drag out)");
    check(!ina_touch_event_from_normalized(&ev, INA_TOUCH_PHASE_BEGAN, 7,
                                           NAN, 0.5, 440, 956, 0),
          "normalized NaN rejected");
    check(!ina_touch_event_from_normalized(&ev, INA_TOUCH_PHASE_BEGAN, 7,
                                           0.5, 0.5, 0, 956, 0),
          "normalized zero window rejected");
    check(!ina_touch_event_from_normalized(&ev, 99, 7, 0.5, 0.5, 440, 956, 0),
          "invalid phase rejected");

    /* pixels -> points: 1320x2868 surface (3x) over 440x956pt */
    check(ina_touch_event_from_pixels(&ev, INA_TOUCH_PHASE_ENDED, 3,
                                      660, 804, 1320, 2868, 440, 956, 2),
          "pixel conversion ok");
    check(near(ev.x, 220) && near(ev.y, 268), "660,804px @3x -> 220,268pt");
    check(!ina_touch_event_from_pixels(&ev, INA_TOUCH_PHASE_ENDED, 3,
                                       660, 804, 0, 2868, 440, 956, 2),
          "pixel zero surface rejected");

    /* tracker: down/move/up-inside, captured target, previous point */
    InaTouchState st;
    ina_touch_state_init(&st);
    int target_a = 1, target_b = 2;
    InaTouchTrack snap;
    InaTouchEvent down = {1, INA_TOUCH_PHASE_BEGAN, 220, 268, 10, 0};
    check(ina_touch_state_begin(&st, &down, &target_a, 1, 1, &snap) ==
              INA_TOUCH_BEGAN && snap.target == &target_a && snap.inside,
          "begin captures target");
    check(ina_touch_state_begin(&st, &down, &target_b, 1, 1, NULL) ==
              INA_TOUCH_IGNORED,
          "duplicate down same pointer ignored");
    InaTouchEvent move = {1, INA_TOUCH_PHASE_MOVED, 220, 900, 10.1, 0};
    check(ina_touch_state_update(&st, &move, 0, &snap) == INA_TOUCH_MOVED &&
          !snap.inside && near(snap.previous.y, 268) &&
          snap.target == &target_a,
          "move outside keeps captured target, previous tracked");
    InaTouchEvent up = {1, INA_TOUCH_PHASE_ENDED, 220, 900, 10.2, 0};
    check(ina_touch_state_update(&st, &up, 0, &snap) ==
              INA_TOUCH_ENDED_OUTSIDE && snap.target == &target_a,
          "up outside outcome, snapshot keeps target");
    check(ina_touch_state_active_count(&st) == 0, "track freed after up");
    check(ina_touch_state_update(&st, &up, 1, NULL) == INA_TOUCH_IGNORED,
          "up without down ignored");

    /* cancel outcome + multi-pointer independence */
    InaTouchEvent down2 = {2, INA_TOUCH_PHASE_BEGAN, 100, 400, 11, 0};
    InaTouchEvent down3 = {3, INA_TOUCH_PHASE_BEGAN, 300, 400, 11, 0};
    ina_touch_state_begin(&st, &down2, &target_a, 1, 1, NULL);
    ina_touch_state_begin(&st, &down3, &target_b, 1, 1, NULL);
    check(ina_touch_state_active_count(&st) == 2, "two pointers tracked");
    InaTouchEvent cancel2 = {2, INA_TOUCH_PHASE_CANCELLED, 100, 400, 11.1, 0};
    check(ina_touch_state_update(&st, &cancel2, 1, &snap) ==
              INA_TOUCH_CANCELLED && snap.target == &target_a,
          "cancel outcome with captured target");
    InaTouchEvent up3 = {3, INA_TOUCH_PHASE_ENDED, 300, 400, 11.2, 0};
    check(ina_touch_state_update(&st, &up3, 1, &snap) ==
              INA_TOUCH_ENDED_INSIDE && snap.target == &target_b,
          "second pointer unaffected by first cancel");

    /* slot exhaustion */
    for (int i = 0; i < INA_TOUCH_MAX_POINTERS; i++) {
        InaTouchEvent d = {100 + i, INA_TOUCH_PHASE_BEGAN, 0, 0, 12, 0};
        ina_touch_state_begin(&st, &d, &target_a, 1, 1, NULL);
    }
    InaTouchEvent extra = {999, INA_TOUCH_PHASE_BEGAN, 0, 0, 12, 0};
    check(ina_touch_state_begin(&st, &extra, &target_a, 1, 1, NULL) ==
              INA_TOUCH_IGNORED,
          "pointer table full -> ignored, no crash");

    printf(failures ? "TOUCH HOST TEST FAIL (%d)\n" : "TOUCH HOST TEST PASS\n",
           failures);
    return failures ? 1 : 0;
}
