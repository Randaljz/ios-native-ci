# Input / touch

Clean-room touch pipeline: host event → hit-test → captured target →
`UIControl` actions and/or `touchesBegan/Moved/Ended/Cancelled`.
No Apple code. Proven by `tests/touch_host_test.c` (pure core),
`tests/touch_dispatch_host_test.c` (real dispatch, any host arch) and
`guest/touch.m` (arm64 guest, CI): a tap on a button fires
`touchUpInside`, a tap outside fires nothing.

## Host interface (`src/ina_touch.h`)

The Android layer converts each `MotionEvent` and calls one of:

```c
int ina_dispatch_touch(void *window, const InaTouchEvent *event);
int ina_dispatch_touch_normalized(void *window, int phase, int64_t pointer_id,
                                  double nx, double ny, double timestamp);
int ina_dispatch_touch_pixels(void *window, int phase, int64_t pointer_id,
                              double px, double py, double surface_w_px,
                              double surface_h_px, double timestamp);
int ina_dispatch_touch_cancel_all(void *window); /* host pause */
```

All return 1 if consumed, 0 if ignored (no hit, unknown/duplicate
pointer id, invalid input). Dispatch is **main-thread only**; post
events to the thread that owns the window.

### Coordinates — read this before wiring

| Entry | Units | Origin |
|---|---|---|
| `ina_dispatch_touch` | window **points** (default window 440×956 pt) | window top-left, y down |
| `..._normalized` | fraction of window size, `(0,0)` top-left, `(1,1)` bottom-right | same |
| `..._pixels` | host surface pixels + surface size in px | same |

Points are not device pixels. Pixel conversion is
`x_pt = x_px * window_w_pt / surface_w_px`, so the host only reports
its surface size — no density guessing. Normalized values outside
0..1 are accepted (finger dragged outside); non-finite values and
non-positive sizes are rejected. `INA_TAP_X/Y` and `INA_TOUCH_SCRIPT`
(see below) are in points unless suffixed `n`.

### Android mapping

| Android | Here |
|---|---|
| `ACTION_DOWN` / `ACTION_POINTER_DOWN` | `INA_TOUCH_PHASE_BEGAN` (0) |
| `ACTION_MOVE` | `INA_TOUCH_PHASE_MOVED` (1), one call per pointer |
| `ACTION_UP` / `ACTION_POINTER_UP` | `INA_TOUCH_PHASE_ENDED` (3) |
| `ACTION_CANCEL` | `INA_TOUCH_PHASE_CANCELLED` (4) |
| `getPointerId(i)` | `pointer_id` (stable for the contact's life) |
| `getX(i)/getY(i)` + view size | `ina_dispatch_touch_pixels` |
| `eventTime / 1000.0` | `timestamp` (monotonic seconds; 0 = stamp on arrival) |
| `onPause` / surface destroyed | `ina_dispatch_touch_cancel_all` |

Up to 10 simultaneous pointers. A duplicate DOWN for a live pointer
id, and MOVE/UP/CANCEL for an unknown id, are ignored.

## Semantics

- **Hit-testing** (`-[UIView hitTest:withEvent:]`): front-to-back
  (last added first); hidden, `alpha < 0.01` and
  `userInteractionEnabled == NO` subtrees are skipped, so labels and
  image views (interaction off by default) let touches fall through.
  Containment is half-open (`pointInside:`): the right/bottom edge is
  outside. `bounds.origin` (scroll offset) is honoured, so scrolled
  content is hittable where it is visible. A child outside its
  parent is only hittable inside the parent.
- **Capture**: the hit view keeps the whole gesture. Moving outside
  does not retarget.
- **UIControl**: DOWN sets `highlighted/tracking/touchInside` and
  fires `touchDown`. MOVE fires `touchDragInside/Outside` plus
  `touchDragEnter/Exit` on crossing, and `highlighted` follows
  inside-ness (pressed buttons also render darker). UP fires
  `touchUpInside` + `primaryActionTriggered` if inside, else
  `touchUpOutside`; pressed state is cleared before the action runs.
  CANCEL fires `touchCancel` and never an action. A disabled control
  is still the hit view (blocks views behind) but receives no events
  and never shows pressed.
- **Targets**: multiple target/action pairs, each with its own event
  mask; `sendActionsForControlEvents:` fires only matching masks.
  Actions may take `(sender)` or `(sender, event)`.
  `removeTarget:action:forControlEvents:` unregisters.
  State (`state`, `isHighlighted/Enabled/Selected/Tracking/
  TouchInside`) lives in a side table so guest `UIButton` subclass
  ivar offsets do not shift.
- **Plain views**: `touchesBegan/Moved/Ended/Cancelled` receive an
  `NSSet` with one `UITouch` and a `UIEvent` (`allTouches`,
  `touchesForView/Window:`). `UITouch` carries `phase`, `timestamp`,
  `tapCount` (quick repeat tap on the same view within 0.35 s / 44 pt),
  `view`, `window`, `force`, and `locationInView:` /
  `previousLocationInView:` in view coordinates. If the hit view does
  not override the method, delivery forwards up the superview chain,
  then to the root view controller.
- **Compatibility**: `ina_simulate_tap(window, x, y)` is DOWN+UP at
  one point; `UIApplicationMain` still auto-taps the first button, or
  runs `INA_TOUCH_SCRIPT="down:220,268;move:220,900;up:220,900"`
  (points; `down:0.5,0.28n;up:0.5,0.28n` normalized; `down@2:...`
  pointer id) when set.

## Honest limits

- Single window's active pointers; a DOWN on a different window
  cancels the previous window's gesture first.
- No gesture recognizers, no `touchesEstimatedPropertiesUpdated`,
  no hover/pencil/force beyond reporting `pressure` as `force`, no
  `touchDownRepeat` (double-tap is exposed via `tapCount` only).
- No transforms: hit-testing and `locationInView:` assume
  axis-aligned frames plus scroll offsets.
- `NSSet` has no enumerator yet (`count/anyObject/allObjects/
  containsObject:/member:` only); the set delivered per event holds
  the one touch that changed, not every active touch.
- Control state/target side-table entries are never freed (bounded by
  controls ever touched).
