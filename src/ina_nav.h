/* Scene-layer navigation state for the Feather frame: tab selection,
   Add Source sheet, and the persisted Sources list.
 *
 * Honest scope: the guest's SwiftUI Button action closure for
 * "Add Source" is captured during construction but cannot yet be
 * executed end-to-end (its @State sheet binding lives in guest value
 * storage our interpreter does not own). This module therefore
 * implements the interaction in our scene/renderer layer, seeded with
 * data captured from the guest (tab titles/system images and the
 * action label). It does not fake guest execution: state changes,
 * touch hit-testing, rendering and persistence are real here, and
 * the guest closure is simply not invoked yet.
 *
 * Coordinate contract: same as ina_touch.h — window points in the
 * 440x956 guest frame, origin top-left. The Android host maps device
 * pixels through its FIT_CENTER letterbox into these points and
 * forwards them; ina_nav_touch consumes real InaTouchEvents through
 * the per-pointer state machine in src/touch.c.
 */
#ifndef INA_NAV_H
#define INA_NAV_H

#include "ina_touch.h"

#define INA_NAV_WIDTH 440
#define INA_NAV_HEIGHT 956
#define INA_NAV_MAX_TABS 8
#define INA_NAV_MAX_SOURCES 64
#define INA_NAV_URL_CAP 512

typedef struct {
    char title[64];
    char image[64]; /* SF Symbol name captured from the guest, may be "" */
} InaNavTab;

typedef struct {
    InaNavTab tabs[INA_NAV_MAX_TABS];
    int tab_count;
    int selected;            /* index into tabs, persists for the session */
    int sheet_open;          /* Add Source sheet presented */
    char action_label[64];   /* guest-captured label, default "Add Source" */
    char draft[INA_NAV_URL_CAP]; /* URL field contents while sheet is open */
    char error[128];         /* last validation error, "" = none */
    char sources[INA_NAV_MAX_SOURCES][INA_NAV_URL_CAP];
    int source_count;
    char state_path[512];    /* persistence file (filesDir/HOME), "" = none */
    InaTouchState touch;     /* per-pointer tracking (src/touch.c) */
    int touch_hit;           /* hit id captured at BEGAN, 0 = none */
} InaNavState;

/* Layout rects in guest points, shared by renderer, hit-testing and
   the frame-hits.json the Android host reads. */
typedef struct {
    InaRect tab_bar;
    InaRect tabs[INA_NAV_MAX_TABS];
    InaRect action;          /* Add Source button (Sources tab only) */
    int has_action;
    InaRect card;            /* content card */
    InaRect sheet, field, add, cancel;
} InaNavLayout;

enum {
    INA_NAV_NONE = 0,
    INA_NAV_TAB_CHANGED = 1,
    INA_NAV_SHEET_OPENED = 2,
    INA_NAV_SHEET_CLOSED = 3,   /* Cancel or tap outside the sheet */
    INA_NAV_SOURCE_ADDED = 4,
    INA_NAV_INVALID_URL = 5,    /* sheet stays open, error set */
    INA_NAV_FIELD_TAPPED = 6    /* host should focus its text field */
};

/* Init with guest-captured tabs (NULL/0 = Feather defaults
   Sources/Library/Certificates/Settings). state_path may be NULL, in
   which case INA_NAV_STATE_PATH / $HOME/ina-nav-state.txt is used.
   Loads persisted selection + sources if the file exists. */
void ina_nav_init(InaNavState *nav, const InaNavTab *tabs, int tab_count,
                  const char *action_label, const char *state_path);
const char *ina_nav_selected_title(const InaNavState *nav);
int ina_nav_selected_is_sources(const InaNavState *nav);
void ina_nav_layout(const InaNavState *nav, InaNavLayout *out);

/* Feed one touch event (window points). Returns an INA_NAV_* action
   when a tap completes (ENDED inside the rect captured at BEGAN). */
int ina_nav_touch(InaNavState *nav, const InaTouchEvent *event);
/* Convenience: BEGAN+ENDED tap at one point. */
int ina_nav_tap(InaNavState *nav, double x, double y);

void ina_nav_set_draft(InaNavState *nav, const char *text);
/* Validate + add the draft (or url if non-NULL). Returns
   INA_NAV_SOURCE_ADDED / INA_NAV_INVALID_URL. Persists on success. */
int ina_nav_submit(InaNavState *nav, const char *url);
int ina_nav_url_valid(const char *url);

int ina_nav_save(const InaNavState *nav);
int ina_nav_load(InaNavState *nav);

/* Render the current page (440x956 PNG) and write frame-hits.json
   beside it in the existing host format. Returns 1 on success. */
int ina_nav_render(InaNavState *nav, const char *frame_png_path);

/* Session driver used by the SwiftUI scene lane after guest
   construction: init from captured tabs, apply one-shot env commands
   (INA_TAP="x,y", INA_ADD_SOURCE_URL=...), render, then if
   INA_INTERACTIVE=1 loop on stdin lines:
     tap <x> <y> | draft <text> | add <url> | cancel | quit
   re-rendering after each and printing "INA_FRAME_READY ..." to
   stdout so the Android host reloads the frame. Returns 1 if a
   frame was rendered. */
int ina_nav_session(const char *frame_png_path, const InaNavTab *tabs,
                    int tab_count, const char *action_label);

#endif
