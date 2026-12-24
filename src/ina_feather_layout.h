/* ina_feather_layout — clean-room full-screen Feather (SwiftUI-style)
 * frame layout: large navigation title, empty grouped list card with a
 * proper primary action, and a bottom tab bar with drawn icons (never
 * SF Symbol names as text) plus labels.
 *
 * Input is what the guest actually constructed (Tab title/systemImage
 * pairs captured by the SwiftUI lane, the section title, and a captured
 * action label). Decoding rules:
 *   - a human title wins ("Certificates" stays "Certificates");
 *   - a dotted system-image name is never a label: it is mapped
 *     (globe.desk -> Sources, square.grid.2x2 -> Library,
 *      gearshape.2 -> Settings, signature/seal/key -> Certificates);
 *   - Feather's four tabs are completed in canonical order
 *     Sources/Library/Certificates/Settings when capture missed one,
 *     so the tab bar is always usable; extra captured tabs are kept.
 * No Apple code, fonts, or assets; icons are drawn with lines/circles.
 */
#ifndef INA_FEATHER_LAYOUT_H
#define INA_FEATHER_LAYOUT_H

#include "ina_text_layout.h"

#define INA_FEATHER_MAX_TABS 8
#define INA_FEATHER_WIDTH 440
#define INA_FEATHER_HEIGHT 956

typedef struct {
    const char *title;        /* may be NULL/empty/dotted image name */
    const char *system_image; /* may be NULL/empty */
} InaFeatherTabInput;

typedef struct {
    char title[64];
    char system_image[64];
    int selected;
    InaTLRect frame;       /* whole tab slot in the tab bar */
    double label_width;    /* measured drawn label width (<= slot - 8) */
    int label_scale;
} InaFeatherTabLayout;

typedef struct {
    char title[64];
    char action[64];
    InaFeatherTabLayout tabs[INA_FEATHER_MAX_TABS];
    int tab_count;
    int selected_index;
    InaTLRect title_frame;
    InaTLRect card_frame;
    InaTLRect action_frame;  /* primary button, >= 64pt tall */
    InaTLRect tabbar_frame;
} InaFeatherLayout;

/* "globe.desk" -> "Sources" etc.; "" when unknown. Never returns the
 * dotted name itself. */
const char *ina_feather_label_for_system_image(const char *system_image);
/* 1 when s looks like a human label (non-empty, printable, no dot). */
int ina_feather_is_human_label(const char *s);

/* Normalize captured tabs/title/action into a complete layout model
 * (frames are filled by ina_feather_render_fb; tab order/selection/
 * labels/action are decided here). Returns tab_count. */
int ina_feather_normalize(const char *title, const char *action,
                          const InaFeatherTabInput *tabs, int tab_count,
                          InaFeatherLayout *out);

/* Render the full 440x956-style layout into fb (any size; metrics are
 * computed from fb->width/height, designed for 440x956). Fills *out
 * (may be NULL) with measured frames/label widths. Returns tab_count,
 * 0 on bad input. */
int ina_feather_render_fb(InaTLFramebuffer *fb, const char *title,
                          const char *action,
                          const InaFeatherTabInput *tabs, int tab_count,
                          InaFeatherLayout *out);

/* Render to a 440x956 PNG at path and write frame-hits.json beside it
 * (guest-point hit rects: action button + tabs) for the Android host.
 * Returns tab_count, 0 on failure. */
int ina_feather_render_png(const char *path, const char *title,
                           const char *action,
                           const InaFeatherTabInput *tabs, int tab_count,
                           InaFeatherLayout *out);

#endif
