/* Host dispatch test: runs the real uikit.c hit-testing + touch
   dispatch on any architecture (the arm64 guest proof is
   guest/touch.m on CI). Links every runtime source except loader.c.
   A tap on the button must fire; a tap outside must not. */
#include "../src/ina_touch.h"
#include <stdio.h>
#include <string.h>

static int failures;
static void check(int cond, const char *what) {
    printf("%s %s\n", cond ? "ok  " : "FAIL", what);
    if (!cond) failures++;
}

static long down_count, up_in_count, up_out_count, cancel_count;
static long tv_began, tv_ended, tv_cancelled;
static void handler_down(void *self, void *sel, void *sender) {
    (void)self; (void)sel; (void)sender; down_count++;
}
static void handler_up_in(void *self, void *sel, void *sender) {
    (void)self; (void)sel; (void)sender; up_in_count++;
}
static void handler_up_out(void *self, void *sel, void *sender) {
    (void)self; (void)sel; (void)sender; up_out_count++;
}
static void handler_cancel(void *self, void *sel, void *sender) {
    (void)self; (void)sel; (void)sender; cancel_count++;
}
static const InaHostMethod handler_methods[] = {
    {"onDown:", "v24@0:8@16", (void *)handler_down},
    {"onUpInside:", "v24@0:8@16", (void *)handler_up_in},
    {"onUpOutside:", "v24@0:8@16", (void *)handler_up_out},
    {"onCancel:", "v24@0:8@16", (void *)handler_cancel},
};
static InaHostClassDef handler_def = {
    .methods = {4, handler_methods}, .class_methods = {0, NULL},
    .name = "TouchTestHandler", .super_name = "NSObject",
    .instance_size = sizeof(void *),
};
static void tv_began_m(void *self, void *sel, void *t, void *e) {
    (void)self; (void)sel; (void)e;
    tv_began++;
    /* touches set must contain exactly this touch, phase began */
    long n = (long)(uintptr_t)ina_msg0(t, "count");
    void *touch = ina_msg0(t, "anyObject");
    long phase = touch ? (long)(uintptr_t)ina_msg0(touch, "phase") : -1;
    check(n == 1 && phase == INA_TOUCH_PHASE_BEGAN,
          "touchesBegan set count=1 phase=began");
}
static void tv_ended_m(void *self, void *sel, void *t, void *e) {
    (void)self; (void)sel; (void)t; (void)e; tv_ended++;
}
static void tv_cancelled_m(void *self, void *sel, void *t, void *e) {
    (void)self; (void)sel; (void)t; (void)e; tv_cancelled++;
}
static const InaHostMethod tv_methods[] = {
    {"touchesBegan:withEvent:", "v32@0:8@16@24", (void *)tv_began_m},
    {"touchesEnded:withEvent:", "v32@0:8@16@24", (void *)tv_ended_m},
    {"touchesCancelled:withEvent:", "v32@0:8@16@24",
     (void *)tv_cancelled_m},
};
static InaHostClassDef tv_def = {
    .methods = {3, tv_methods}, .class_methods = {0, NULL},
    .name = "TouchTestView", .super_name = "UIView",
    .instance_size = sizeof(InaUIView),
};

static void *new_view(const char *class_name, InaRect frame) {
    void *obj = ina_alloc_object(ina_class_named(class_name));
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, "initWithFrame:");
    ((void *(*)(void *, void *, InaRect))imp)(
        obj, (void *)"initWithFrame:", frame);
    return obj;
}
static void add_target(void *control, void *target, const char *action,
                       unsigned long events) {
    InaIMP imp = (InaIMP)ina_lookup_imp(
        *(void **)control, "addTarget:action:forControlEvents:");
    ((void (*)(void *, void *, void *, const char *, unsigned long))imp)(
        control, (void *)"addTarget:action:forControlEvents:", target,
        action, events);
}
static int send_touch(void *window, int phase, long long id, double x,
                      double y, double ts) {
    InaTouchEvent event = {id, phase, x, y, ts, 0};
    return ina_dispatch_touch(window, &event);
}

int main(void) {
    ina_register_host_class(&handler_def);
    ina_register_host_class(&tv_def);
    ina_runtime_init();

    void *window = new_view("UIWindow", (InaRect){{0, 0}, {440, 956}});
    void *root = new_view("UIView", (InaRect){{0, 0}, {440, 956}});
    ina_msg1(window, "addSubview:", root);
    void *handler = ina_alloc_object(&handler_def.cls);
    void *button = new_view("UIButton", (InaRect){{110, 240}, {220, 56}});
    add_target(button, handler, "onDown:", INA_CONTROL_EVENT_TOUCH_DOWN);
    add_target(button, handler, "onUpInside:",
               INA_CONTROL_EVENT_TOUCH_UP_INSIDE);
    add_target(button, handler, "onUpOutside:",
               INA_CONTROL_EVENT_TOUCH_UP_OUTSIDE);
    add_target(button, handler, "onCancel:", INA_CONTROL_EVENT_TOUCH_CANCEL);
    ina_msg1(root, "addSubview:", button);
    void *plain = new_view("TouchTestView", (InaRect){{20, 700}, {200, 80}});
    ina_msg1(root, "addSubview:", plain);

    /* hit-testing */
    InaIMP hit_imp = (InaIMP)ina_lookup_imp(*(void **)window,
                                            "hitTest:withEvent:");
    void *hit = ((void *(*)(void *, void *, InaPoint, void *))hit_imp)(
        window, (void *)"hitTest:withEvent:", (InaPoint){220, 268}, NULL);
    check(hit == button, "hitTest centre hits button");
    hit = ((void *(*)(void *, void *, InaPoint, void *))hit_imp)(
        window, (void *)"hitTest:withEvent:", (InaPoint){400, 900}, NULL);
    check(hit == root, "hitTest outside hits root");

    /* tap on target */
    check(send_touch(window, INA_TOUCH_PHASE_BEGAN, 1, 220, 268, 100) == 1,
          "down on button consumed");
    check((long)(uintptr_t)ina_msg0(button, "isHighlighted") == 1 &&
          (long)(uintptr_t)ina_msg0(button, "isTracking") == 1,
          "pressed state while down");
    check(down_count == 1 && up_in_count == 0, "touchDown before up");
    send_touch(window, INA_TOUCH_PHASE_ENDED, 1, 220, 268, 100.1);
    check(up_in_count == 1 &&
          (long)(uintptr_t)ina_msg0(button, "isHighlighted") == 0,
          "tap on target fires touchUpInside, unpressed");

    /* tap outside target */
    send_touch(window, INA_TOUCH_PHASE_BEGAN, 1, 400, 900, 101);
    send_touch(window, INA_TOUCH_PHASE_ENDED, 1, 400, 900, 101.1);
    check(down_count == 1 && up_in_count == 1,
          "tap outside button fires nothing");
    check(send_touch(window, INA_TOUCH_PHASE_BEGAN, 1, -5, -5, 101.5) == 0,
          "touch outside window ignored");

    /* drag out, up outside */
    send_touch(window, INA_TOUCH_PHASE_BEGAN, 1, 220, 268, 102);
    send_touch(window, INA_TOUCH_PHASE_MOVED, 1, 220, 600, 102.05);
    check((long)(uintptr_t)ina_msg0(button, "isHighlighted") == 0 &&
          (long)(uintptr_t)ina_msg0(button, "isTracking") == 1,
          "drag out unpresses, still tracking");
    send_touch(window, INA_TOUCH_PHASE_ENDED, 1, 220, 600, 102.1);
    check(up_out_count == 1 && up_in_count == 1,
          "up outside fires touchUpOutside only");

    /* cancel */
    send_touch(window, INA_TOUCH_PHASE_BEGAN, 1, 220, 268, 103);
    send_touch(window, INA_TOUCH_PHASE_CANCELLED, 1, 220, 268, 103.05);
    check(cancel_count == 1 && up_in_count == 1 &&
          (long)(uintptr_t)ina_msg0(button, "isHighlighted") == 0,
          "cancel fires touchCancel, no action");

    /* plain view callbacks + normalized entry */
    send_touch(window, INA_TOUCH_PHASE_BEGAN, 1, 120, 740, 104);
    send_touch(window, INA_TOUCH_PHASE_ENDED, 1, 120, 740, 104.1);
    check(tv_began == 1 && tv_ended == 1, "plain view began/ended");
    ina_dispatch_touch_normalized(window, INA_TOUCH_PHASE_BEGAN, 1,
                                  0.5, 268.0 / 956.0, 105);
    ina_dispatch_touch_normalized(window, INA_TOUCH_PHASE_ENDED, 1,
                                  0.5, 268.0 / 956.0, 105.1);
    check(up_in_count == 2, "normalized tap hits button");
    ina_dispatch_touch_pixels(window, INA_TOUCH_PHASE_BEGAN, 1, 660, 804,
                              1320, 2868, 106);
    ina_dispatch_touch_pixels(window, INA_TOUCH_PHASE_ENDED, 1, 660, 804,
                              1320, 2868, 106.1);
    check(up_in_count == 3, "pixel tap hits button");

    printf(failures ? "TOUCH DISPATCH HOST TEST FAIL (%d)\n"
                    : "TOUCH DISPATCH HOST TEST PASS\n", failures);
    return failures ? 1 : 0;
}
