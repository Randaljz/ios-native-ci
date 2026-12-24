/* Touch/input guest: proves hit-testing, the down/move/up/cancel
   event model, pressed state, and that a tap on a button fires its
   action while a tap outside does not. Touches are injected through
   the host dispatch API (the same entry an Android layer calls);
   everything asserted is ordinary UIKit surface. Own-compiled arm64
   Mach-O; no Apple SDK/headers/libraries. */
#import "ina_uikit.h"

static int failures;
static void check(int cond, const char *what) {
    const char *mark = cond ? "ok   " : "FAIL ";
    write(1, mark, 5);
    unsigned long n = 0; while (what[n]) n++;
    write(1, what, n); write(1, "\n", 1);
    if (!cond) failures++;
}
static int near(double a, double b) {
    double d = a - b;
    return d < 0.001 && d > -0.001;
}

/* control-event counters, indexed by button tag (1..5) */
static long downCount[8], upInCount[8], upOutCount[8], cancelCount[8];
static long primaryCount, secondTargetCount, tempTargetCount;
static long dragInCount, dragOutCount, dragEnterCount, dragExitCount;
static int highlightedAtDown;
static id g_statusLabel;

@interface TouchHandler : NSObject
@end
@implementation TouchHandler
- (void)onDown:(id)sender {
    downCount[[sender tag]]++;
    highlightedAtDown = [sender isHighlighted];
}
- (void)onUpInside:(id)sender {
    upInCount[[sender tag]]++;
    if ([sender tag] == 1) [g_statusLabel setText:@"Sudah diketuk!"];
}
- (void)onUpOutside:(id)sender { upOutCount[[sender tag]]++; }
- (void)onCancel:(id)sender { cancelCount[[sender tag]]++; }
- (void)onPrimary:(id)sender { (void)sender; primaryCount++; }
- (void)onSecond:(id)sender { (void)sender; secondTargetCount++; }
- (void)onTemp:(id)sender { (void)sender; tempTargetCount++; }
- (void)onDragInside:(id)sender { (void)sender; dragInCount++; }
- (void)onDragOutside:(id)sender { (void)sender; dragOutCount++; }
- (void)onDragEnter:(id)sender { (void)sender; dragEnterCount++; }
- (void)onDragExit:(id)sender { (void)sender; dragExitCount++; }
@end

/* plain view receiving touches* callbacks */
static long tvBegan, tvMoved, tvEnded, tvCancelled;
static long tvPhase, tvTapCount, tvSetCount, tvEventCount;
static double tvLocX, tvLocY, tvPrevX, tvPrevY;
@interface TouchView : UIView
@end
@implementation TouchView
- (void)record:(id)touches withEvent:(id)event {
    id touch = [touches anyObject];
    tvPhase = [touch phase];
    tvTapCount = [touch tapCount];
    tvSetCount = [touches count];
    tvEventCount = [[event allTouches] count];
    CGPoint loc = [touch locationInView:self];
    tvLocX = loc.x; tvLocY = loc.y;
    CGPoint prev = [touch previousLocationInView:self];
    tvPrevX = prev.x; tvPrevY = prev.y;
}
- (void)touchesBegan:(id)touches withEvent:(id)event {
    tvBegan++; [self record:touches withEvent:event];
}
- (void)touchesMoved:(id)touches withEvent:(id)event {
    tvMoved++; [self record:touches withEvent:event];
}
- (void)touchesEnded:(id)touches withEvent:(id)event {
    tvEnded++; [self record:touches withEvent:event];
}
- (void)touchesCancelled:(id)touches withEvent:(id)event {
    tvCancelled++; [self record:touches withEvent:event];
}
@end

static id g_window;
static int sendTouch(int phase, long long pointerId, double x, double y,
                     double timestamp) {
    struct InaTouchEvent event;
    event.pointer_id = pointerId;
    event.phase = phase;
    event.x = x; event.y = y;
    event.timestamp = timestamp;
    event.pressure = 0;
    return ina_dispatch_touch(g_window, &event);
}
static void tapAt(double x, double y, double timestamp) {
    sendTouch(UITouchPhaseBegan, 1, x, y, timestamp);
    sendTouch(UITouchPhaseEnded, 1, x, y, timestamp + 0.05);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    write(1, "touch guest native\n", 19);

    g_window = [[UIWindow alloc] initWithFrame:CGRectMake(0, 0, 440, 956)];
    id root = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 440, 956)];
    [g_window addSubview:root];
    [g_window makeKeyAndVisible];
    id handler = [[TouchHandler alloc] init];

    g_statusLabel = [[UILabel alloc] initWithFrame:CGRectMake(20, 150, 400, 40)];
    [g_statusLabel setText:@"Belum diketuk"];
    [root addSubview:g_statusLabel];

    /* button A (tag 1), centre 220,268 */
    id buttonA = [[UIButton alloc] initWithFrame:CGRectMake(110, 240, 220, 56)];
    [buttonA setTag:1];
    [buttonA setTitle:@"A" forState:0];
    [buttonA addTarget:handler action:@selector(onDown:)
        forControlEvents:UIControlEventTouchDown];
    [buttonA addTarget:handler action:@selector(onUpInside:)
        forControlEvents:UIControlEventTouchUpInside];
    [buttonA addTarget:handler action:@selector(onUpOutside:)
        forControlEvents:UIControlEventTouchUpOutside];
    [buttonA addTarget:handler action:@selector(onCancel:)
        forControlEvents:UIControlEventTouchCancel];
    [buttonA addTarget:handler action:@selector(onPrimary:)
        forControlEvents:UIControlEventPrimaryActionTriggered];
    [buttonA addTarget:handler action:@selector(onSecond:)
        forControlEvents:UIControlEventTouchUpInside];
    [buttonA addTarget:handler action:@selector(onDragInside:)
        forControlEvents:UIControlEventTouchDragInside];
    [buttonA addTarget:handler action:@selector(onDragOutside:)
        forControlEvents:UIControlEventTouchDragOutside];
    [buttonA addTarget:handler action:@selector(onDragEnter:)
        forControlEvents:UIControlEventTouchDragEnter];
    [buttonA addTarget:handler action:@selector(onDragExit:)
        forControlEvents:UIControlEventTouchDragExit];
    [root addSubview:buttonA];

    /* label strip in front of A's top edge: interaction off by
       default, so touches fall through to the button */
    id strip = [[UILabel alloc] initWithFrame:CGRectMake(110, 240, 220, 20)];
    [strip setText:@"strip"];
    [root addSubview:strip];

    /* button D (tag 4) in front, overlapping A's right side */
    id buttonD = [[UIButton alloc] initWithFrame:CGRectMake(280, 240, 100, 56)];
    [buttonD setTag:4];
    [buttonD addTarget:handler action:@selector(onUpInside:)
        forControlEvents:UIControlEventTouchUpInside];
    [root addSubview:buttonD];

    /* button B (tag 2), centre 220,388, with hidden + transparent
       views in front of it */
    id buttonB = [[UIButton alloc] initWithFrame:CGRectMake(110, 360, 220, 56)];
    [buttonB setTag:2];
    [buttonB addTarget:handler action:@selector(onDown:)
        forControlEvents:UIControlEventTouchDown];
    [buttonB addTarget:handler action:@selector(onUpInside:)
        forControlEvents:UIControlEventTouchUpInside];
    [buttonB addTarget:handler action:@selector(onCancel:)
        forControlEvents:UIControlEventTouchCancel];
    [buttonB addTarget:handler action:@selector(onTemp:)
        forControlEvents:UIControlEventTouchDown];
    [buttonB removeTarget:handler action:@selector(onTemp:)
        forControlEvents:UIControlEventTouchDown];
    [root addSubview:buttonB];
    id hiddenView = [[UIView alloc] initWithFrame:CGRectMake(110, 360, 220, 56)];
    [hiddenView setHidden:YES];
    [root addSubview:hiddenView];
    id alphaView = [[UIView alloc] initWithFrame:CGRectMake(110, 360, 220, 56)];
    [alphaView setAlpha:0];
    [root addSubview:alphaView];

    /* button C (tag 3), disabled, centre 220,508 */
    id buttonC = [[UIButton alloc] initWithFrame:CGRectMake(110, 480, 220, 56)];
    [buttonC setTag:3];
    [buttonC setEnabled:NO];
    [buttonC addTarget:handler action:@selector(onDown:)
        forControlEvents:UIControlEventTouchDown];
    [buttonC addTarget:handler action:@selector(onUpInside:)
        forControlEvents:UIControlEventTouchUpInside];
    [root addSubview:buttonC];

    /* plain touch view with a non-overriding child in front */
    id touchView = [[TouchView alloc] initWithFrame:CGRectMake(20, 700, 200, 80)];
    [root addSubview:touchView];
    id child = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 50, 50)];
    [touchView addSubview:child];

    /* scrolled button E (tag 5): content y 300, offset 250, scroll
       view at y 820 -> visible centre 120,895 */
    id scroll = [[UIScrollView alloc] initWithFrame:CGRectMake(20, 820, 200, 100)];
    [root addSubview:scroll];
    id buttonE = [[UIButton alloc] initWithFrame:CGRectMake(0, 300, 200, 50)];
    [buttonE setTag:5];
    [buttonE addTarget:handler action:@selector(onUpInside:)
        forControlEvents:UIControlEventTouchUpInside];
    [scroll addSubview:buttonE];
    [scroll setContentOffset:CGPointMake(0, 250)];

    /* ---- hit-testing ---- */
    check([g_window hitTest:CGPointMake(220, 268) withEvent:nil] == buttonA,
          "hitTest centre hits button A");
    check([g_window hitTest:CGPointMake(220, 250) withEvent:nil] == buttonA,
          "hitTest falls through label strip to button A");
    check([g_window hitTest:CGPointMake(300, 268) withEvent:nil] == buttonD,
          "hitTest front-most overlapping button D wins");
    check([g_window hitTest:CGPointMake(220, 388) withEvent:nil] == buttonB,
          "hitTest skips hidden and transparent views");
    check([g_window hitTest:CGPointMake(400, 900) withEvent:nil] == root,
          "hitTest outside buttons hits root view");
    check([g_window hitTest:CGPointMake(120, 895) withEvent:nil] == buttonE,
          "hitTest inside scrolled content hits button E");
    check([g_window hitTest:CGPointMake(220, 508) withEvent:nil] == buttonC,
          "hitTest disabled button still blocks");
    check([buttonA pointInside:CGPointMake(110, 28) withEvent:nil] &&
          ![buttonA pointInside:CGPointMake(220, 28) withEvent:nil],
          "pointInside half-open right edge");
    CGPoint win = [buttonA convertPoint:CGPointMake(110, 28) toView:nil];
    CGPoint loc = [buttonA convertPoint:CGPointMake(220, 268) fromView:nil];
    check(near(win.x, 220) && near(win.y, 268) && near(loc.x, 110) &&
          near(loc.y, 28), "convertPoint to/from window");

    double t = 100;
    /* ---- tap on target: down (pressed) -> move -> up inside ---- */
    check(sendTouch(UITouchPhaseBegan, 1, 220, 268, t) == 1,
          "touch down on button consumed");
    check([buttonA isHighlighted] && [buttonA isTracking] &&
          [buttonA isTouchInside] &&
          ([buttonA state] & UIControlStateHighlighted),
          "pressed state while finger down");
    check(downCount[1] == 1 && highlightedAtDown && upInCount[1] == 0,
          "touchDown fired, touchUpInside not yet");
    sendTouch(UITouchPhaseMoved, 1, 230, 270, t + 0.05);
    check(dragInCount == 1 && [buttonA isHighlighted],
          "drag inside keeps pressed");
    sendTouch(UITouchPhaseMoved, 1, 220, 600, t + 0.1);
    check(dragExitCount == 1 && dragOutCount == 1 &&
          ![buttonA isHighlighted] && ![buttonA isTouchInside] &&
          [buttonA isTracking],
          "drag out: exit+outside, unpressed, still tracking");
    sendTouch(UITouchPhaseMoved, 1, 220, 268, t + 0.15);
    check(dragEnterCount == 1 && [buttonA isHighlighted],
          "drag back in: enter, pressed again");
    sendTouch(UITouchPhaseEnded, 1, 220, 268, t + 0.2);
    check(upInCount[1] == 1 && primaryCount == 1 && secondTargetCount == 1,
          "tap on target fires touchUpInside+primary, both targets");
    check(![buttonA isHighlighted] && ![buttonA isTracking] &&
          [[g_statusLabel text] isEqualToString:@"Sudah diketuk!"],
          "released state and label updated by action");

    /* ---- tap outside target: no action ---- */
    t += 1;
    tapAt(400, 900, t);
    check(downCount[1] == 1 && upInCount[1] == 1,
          "tap outside button fires nothing");
    check(sendTouch(UITouchPhaseBegan, 1, -10, -10, t + 0.5) == 0 &&
          upInCount[1] == 1,
          "touch outside window ignored");

    /* ---- down inside, up outside ---- */
    t += 1;
    sendTouch(UITouchPhaseBegan, 1, 220, 268, t);
    sendTouch(UITouchPhaseMoved, 1, 220, 600, t + 0.05);
    sendTouch(UITouchPhaseEnded, 1, 220, 600, t + 0.1);
    check(upOutCount[1] == 1 && upInCount[1] == 1 &&
          ![buttonA isHighlighted],
          "up outside fires touchUpOutside only");

    /* ---- cancel ---- */
    t += 1;
    sendTouch(UITouchPhaseBegan, 1, 220, 268, t);
    check([buttonA isHighlighted], "pressed before cancel");
    sendTouch(UITouchPhaseCancelled, 1, 220, 268, t + 0.05);
    check(cancelCount[1] == 1 && upInCount[1] == 1 &&
          ![buttonA isHighlighted] && ![buttonA isTracking],
          "cancel fires touchCancel, no action, unpressed");

    /* ---- overlap / pass-through / disabled taps ---- */
    t += 1; tapAt(300, 268, t);
    check(upInCount[4] == 1 && upInCount[1] == 1,
          "tap on overlap hits front button D only");
    t += 1; tapAt(220, 388, t);
    check(upInCount[2] == 1 && tempTargetCount == 0,
          "tap through hidden/transparent hits B, removed target silent");
    t += 1; tapAt(220, 508, t);
    check(downCount[3] == 0 && upInCount[3] == 0 &&
          ![buttonC isHighlighted] &&
          ([buttonC state] & UIControlStateDisabled),
          "disabled button: no events, never pressed");

    /* ---- plain view touches* with real UITouch/UIEvent ---- */
    t += 1;
    sendTouch(UITouchPhaseBegan, 1, 120, 740, t);
    check(tvBegan == 1 && tvPhase == UITouchPhaseBegan && tvTapCount == 1 &&
          tvSetCount == 1 && tvEventCount == 1 &&
          near(tvLocX, 100) && near(tvLocY, 40),
          "touchesBegan: set/event/phase/locationInView");
    sendTouch(UITouchPhaseMoved, 1, 130, 750, t + 0.05);
    check(tvMoved == 1 && tvPhase == UITouchPhaseMoved &&
          near(tvLocX, 110) && near(tvPrevX, 100) && near(tvPrevY, 40),
          "touchesMoved: location + previousLocation");
    sendTouch(UITouchPhaseEnded, 1, 130, 750, t + 0.1);
    check(tvEnded == 1 && tvPhase == UITouchPhaseEnded, "touchesEnded");
    t += 1;
    sendTouch(UITouchPhaseBegan, 1, 120, 740, t);
    sendTouch(UITouchPhaseCancelled, 1, 120, 740, t + 0.05);
    check(tvCancelled == 1 && tvEnded == 1 &&
          tvPhase == UITouchPhaseCancelled, "touchesCancelled");
    long beganBefore = tvBegan;
    t += 1; tapAt(30, 710, t); /* child view, no override */
    check(tvBegan == beganBefore + 1,
          "touches forwarded from child to overriding parent");

    /* ---- multi-touch: two pointers, two buttons ---- */
    t += 1;
    long upA = upInCount[1], upB = upInCount[2];
    sendTouch(UITouchPhaseBegan, 1, 220, 268, t);
    sendTouch(UITouchPhaseBegan, 2, 220, 388, t);
    check([buttonA isHighlighted] && [buttonB isHighlighted],
          "multi-touch both pressed");
    sendTouch(UITouchPhaseEnded, 2, 220, 388, t + 0.05);
    check(upInCount[2] == upB + 1 && [buttonA isHighlighted],
          "releasing pointer 2 leaves pointer 1 pressed");
    sendTouch(UITouchPhaseEnded, 1, 220, 268, t + 0.1);
    check(upInCount[1] == upA + 1, "multi-touch both actions fired");

    /* ---- normalized + pixel entry points (Android surface) ---- */
    t += 1; upB = upInCount[2];
    ina_dispatch_touch_normalized(g_window, UITouchPhaseBegan, 1,
                                  220.0 / 440.0, 388.0 / 956.0, t);
    ina_dispatch_touch_normalized(g_window, UITouchPhaseEnded, 1,
                                  220.0 / 440.0, 388.0 / 956.0, t + 0.05);
    check(upInCount[2] == upB + 1, "normalized tap hits button B");
    t += 1; upB = upInCount[2];
    ina_dispatch_touch_pixels(g_window, UITouchPhaseBegan, 1, 660, 1164,
                              1320, 2868, t);
    ina_dispatch_touch_pixels(g_window, UITouchPhaseEnded, 1, 660, 1164,
                              1320, 2868, t + 0.05);
    check(upInCount[2] == upB + 1, "pixel tap (1320x2868 surface) hits B");

    /* ---- unknown / duplicate pointer handling ---- */
    check(sendTouch(UITouchPhaseEnded, 99, 220, 268, t) == 0,
          "up for unknown pointer ignored");
    t += 1;
    long downA = downCount[1];
    check(sendTouch(UITouchPhaseBegan, 5, 220, 268, t) == 1 &&
          sendTouch(UITouchPhaseBegan, 5, 220, 268, t) == 0 &&
          downCount[1] == downA + 1,
          "duplicate down same pointer ignored");
    sendTouch(UITouchPhaseCancelled, 5, 220, 268, t + 0.05);

    /* ---- cancel-all (host pause) ---- */
    t += 1;
    long cancelA = cancelCount[1];
    upA = upInCount[1];
    sendTouch(UITouchPhaseBegan, 6, 220, 268, t);
    sendTouch(UITouchPhaseBegan, 7, 220, 388, t);
    check(ina_dispatch_touch_cancel_all(g_window) == 2 &&
          cancelCount[1] == cancelA + 1 && upInCount[1] == upA &&
          ![buttonA isHighlighted] && ![buttonB isHighlighted],
          "cancel-all cancels both, no actions");

    /* ---- scrolled button tap ---- */
    t += 1; tapAt(120, 895, t);
    check(upInCount[5] == 1, "tap on scrolled button E fires");

    /* ---- double-tap tapCount ---- */
    tapAt(120, 740, 200);
    sendTouch(UITouchPhaseBegan, 1, 120, 740, 200.15);
    check(tvTapCount == 2, "second quick tap has tapCount 2");
    sendTouch(UITouchPhaseEnded, 1, 120, 740, 200.2);

    /* ---- sendActions mask is honoured ---- */
    downA = downCount[1]; upA = upInCount[1];
    [buttonA sendActionsForControlEvents:UIControlEventTouchDown];
    check(downCount[1] == downA + 1 && upInCount[1] == upA,
          "sendActionsForControlEvents fires only matching mask");

    if (failures == 0) write(1, "TOUCH PASS\n", 11);
    else write(1, "TOUCH FAIL\n", 11);
    return failures ? 9 : 0;
}
