/* Host test: Feather tab tap + Add Source sheet + persistence.
 *   cc -O2 -Wall -Wextra -Werror -I src tests/nav_touch_state_test.c \
 *      src/ina_nav.c src/touch.c src/ina_text_layout.c -lm \
 *      -o /tmp/nav_touch_state_test && /tmp/nav_touch_state_test
 * (also: make test-nav) */
#include "ina_nav.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;
#define CHECK(cond, msg)                                                     \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, msg);     \
            failures++;                                                      \
        } else {                                                             \
            printf("ok %s\n", msg);                                          \
        }                                                                    \
    } while (0)

static void tap_rect_center(InaNavState *nav, InaRect r, int *action) {
    *action = ina_nav_tap(nav, r.origin.x + r.size.width / 2,
                          r.origin.y + r.size.height / 2);
}

int main(void) {
    char dir[] = "/tmp/ina-nav-test-XXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 2; }
    char state[256], frame[256], hits[256];
    snprintf(state, sizeof(state), "%s/ina-nav-state.txt", dir);
    snprintf(frame, sizeof(frame), "%s/frame.png", dir);
    snprintf(hits, sizeof(hits), "%s/frame-hits.json", dir);

    InaNavState nav;
    ina_nav_init(&nav, NULL, 0, "Add Source", state);
    CHECK(nav.tab_count == 4, "default Feather tabs = 4");
    CHECK(!strcmp(ina_nav_selected_title(&nav), "Sources"),
          "initial tab Sources");
    CHECK(nav.source_count == 0 && !nav.sheet_open, "clean state");

    /* Tap every tab by its layout rect center (440x956 points). */
    const char *want[4] = {"Library", "Certificates", "Settings",
                           "Sources"};
    int order[4] = {1, 2, 3, 0};
    for (int i = 0; i < 4; i++) {
        InaNavLayout l;
        ina_nav_layout(&nav, &l);
        int action;
        tap_rect_center(&nav, l.tabs[order[i]], &action);
        char msg[96];
        snprintf(msg, sizeof(msg), "tap tab -> %s", want[i]);
        CHECK(action == INA_NAV_TAB_CHANGED &&
                  !strcmp(ina_nav_selected_title(&nav), want[i]),
              msg);
    }
    /* Selected tab persists across a fresh init (session restart). */
    {
        InaNavState again;
        ina_nav_init(&again, NULL, 0, NULL, state);
        CHECK(!strcmp(ina_nav_selected_title(&again), "Sources"),
              "selected tab persisted to state file");
    }

    /* Pixel mapping: 1320x2868 surface (3x) tap on Sources tab center
       must land in the same guest rect via ina_touch_event_from_pixels. */
    {
        InaNavLayout l;
        ina_nav_layout(&nav, &l);
        int a0;
        tap_rect_center(&nav, l.tabs[1], &a0); /* leave Sources first */
        double gx = l.tabs[0].origin.x + l.tabs[0].size.width / 2;
        double gy = l.tabs[0].origin.y + l.tabs[0].size.height / 2;
        InaTouchEvent down, up;
        CHECK(ina_touch_event_from_pixels(&down, INA_TOUCH_PHASE_BEGAN, 7,
                                          gx * 3, gy * 3, 1320, 2868,
                                          440, 956, 1.0) &&
                  ina_touch_event_from_pixels(&up, INA_TOUCH_PHASE_ENDED,
                                              7, gx * 3, gy * 3, 1320,
                                              2868, 440, 956, 1.1),
              "pixel->point conversion accepted");
        ina_nav_touch(&nav, &down);
        int action = ina_nav_touch(&nav, &up);
        CHECK(action == INA_NAV_TAB_CHANGED &&
                  ina_nav_selected_is_sources(&nav),
              "pixel tap selects Sources");
    }

    /* Drag out: BEGAN on Settings, ENDED outside -> no switch. */
    {
        InaNavLayout l;
        ina_nav_layout(&nav, &l);
        double cx = l.tabs[3].origin.x + l.tabs[3].size.width / 2;
        double cy = l.tabs[3].origin.y + l.tabs[3].size.height / 2;
        InaTouchEvent down = {9, INA_TOUCH_PHASE_BEGAN, cx, cy, 2.0, 0};
        InaTouchEvent up = {9, INA_TOUCH_PHASE_ENDED, 220, 400, 2.1, 0};
        ina_nav_touch(&nav, &down);
        int action = ina_nav_touch(&nav, &up);
        CHECK(action == INA_NAV_NONE && ina_nav_selected_is_sources(&nav),
              "drag-out release does not switch tab");
    }

    /* Add Source opens the sheet; Cancel closes it. */
    InaNavLayout l;
    ina_nav_layout(&nav, &l);
    CHECK(l.has_action, "Sources page has Add Source action");
    int action;
    tap_rect_center(&nav, l.action, &action);
    CHECK(action == INA_NAV_SHEET_OPENED && nav.sheet_open,
          "tap Add Source opens sheet");
    ina_nav_layout(&nav, &l);
    tap_rect_center(&nav, l.field, &action);
    CHECK(action == INA_NAV_FIELD_TAPPED && nav.sheet_open,
          "tap URL field keeps sheet open");
    tap_rect_center(&nav, l.cancel, &action);
    CHECK(action == INA_NAV_SHEET_CLOSED && !nav.sheet_open,
          "tap Cancel closes sheet");
    CHECK(nav.source_count == 0, "cancel adds nothing");

    /* Invalid URL: sheet stays open with an error. */
    ina_nav_layout(&nav, &l);
    tap_rect_center(&nav, l.action, &action);
    ina_nav_set_draft(&nav, "not a url");
    ina_nav_layout(&nav, &l);
    tap_rect_center(&nav, l.add, &action);
    CHECK(action == INA_NAV_INVALID_URL && nav.sheet_open &&
              nav.error[0] && nav.source_count == 0,
          "invalid URL rejected, sheet stays open");

    /* Valid URL: added, sheet closes, persisted. */
    ina_nav_set_draft(&nav, "https://example.com/feather-repo.json");
    tap_rect_center(&nav, l.add, &action);
    CHECK(action == INA_NAV_SOURCE_ADDED && !nav.sheet_open &&
              nav.source_count == 1,
          "valid URL added, sheet closes");
    {
        FILE *f = fopen(state, "r");
        char buf[1024] = {0};
        if (f) { size_t n = fread(buf, 1, sizeof(buf) - 1, f); buf[n] = 0; fclose(f); }
        CHECK(strstr(buf, "selected=Sources") &&
                  strstr(buf, "source=https://example.com/feather-repo.json"),
              "state file holds selected tab + source URL");
        InaNavState again;
        ina_nav_init(&again, NULL, 0, NULL, state);
        CHECK(again.source_count == 1 &&
                  !strcmp(again.sources[0],
                          "https://example.com/feather-repo.json") &&
                  ina_nav_selected_is_sources(&again),
              "reload restores Sources tab + source list");
    }

    /* Duplicate + tap-outside-sheet cancel. */
    ina_nav_layout(&nav, &l);
    tap_rect_center(&nav, l.action, &action);
    CHECK(nav.sheet_open, "sheet reopens after add");
    action = ina_nav_tap(&nav, 220, 120); /* outside sheet */
    CHECK(action == INA_NAV_SHEET_CLOSED && !nav.sheet_open,
          "tap outside sheet cancels");
    CHECK(ina_nav_submit(&nav, "https://example.com/feather-repo.json") ==
                  INA_NAV_INVALID_URL &&
              nav.source_count == 1,
          "duplicate source rejected");
    CHECK(ina_nav_submit(&nav, "http://localhost:8080/repo.json") ==
              INA_NAV_SOURCE_ADDED && nav.source_count == 2,
          "second source (localhost) added");

    /* Render: frame + hits reflect sheet state. */
    CHECK(ina_nav_render(&nav, frame) == 1, "render Sources frame");
    {
        FILE *f = fopen(hits, "rb");
        char buf[2048] = {0};
        if (f) { size_t n = fread(buf, 1, sizeof(buf) - 1, f); buf[n] = 0; fclose(f); }
        CHECK(strstr(buf, "\"selected\":\"Sources\"") &&
                  strstr(buf, "\"label\":\"Add Source\"") &&
                  strstr(buf, "\"kind\":\"tab\""),
              "frame-hits.json: selected + action + tabs");
    }
    ina_nav_layout(&nav, &l);
    tap_rect_center(&nav, l.action, &action);
    CHECK(ina_nav_render(&nav, frame) == 1, "render sheet frame");
    {
        FILE *f = fopen(hits, "rb");
        char buf[2048] = {0};
        if (f) { size_t n = fread(buf, 1, sizeof(buf) - 1, f); buf[n] = 0; fclose(f); }
        CHECK(strstr(buf, "\"sheet\":true") &&
                  strstr(buf, "\"kind\":\"field\"") &&
                  strstr(buf, "\"kind\":\"add\"") &&
                  strstr(buf, "\"kind\":\"cancel\""),
              "frame-hits.json: sheet field/Add/Cancel");
    }

    /* Library page renders (search/Signed/Imported) and frame is
       dark: PNG first IDAT is stored blocks, so raw scanlines are
       readable; check corner pixel is near-black. */
    {
        InaNavState lib;
        char libstate[256];
        snprintf(libstate, sizeof(libstate), "%s/lib-state.txt", dir);
        ina_nav_init(&lib, NULL, 0, NULL, libstate);
        InaNavLayout ll;
        ina_nav_layout(&lib, &ll);
        int a2;
        tap_rect_center(&lib, ll.tabs[1], &a2);
        CHECK(a2 == INA_NAV_TAB_CHANGED &&
                  !strcmp(ina_nav_selected_title(&lib), "Library"),
              "tap Library tab switches content");
        CHECK(ina_nav_render(&lib, frame) == 1, "render Library frame");
        FILE *f = fopen(hits, "rb");
        char buf[2048] = {0};
        if (f) { size_t n = fread(buf, 1, sizeof(buf) - 1, f); buf[n] = 0; fclose(f); }
        CHECK(strstr(buf, "\"selected\":\"Library\"") &&
                  strstr(buf, "\"theme\":\"dark\""),
              "frame-hits.json: Library selected, dark theme");
        FILE *pf = fopen(frame, "rb");
        unsigned char head[64] = {0};
        size_t hn = pf ? fread(head, 1, sizeof(head), pf) : 0;
        if (pf) fclose(pf);
        /* PNG sig+IHDR+IDAT header+zlib+stored header+filter byte,
           then first pixel RGBA. */
        CHECK(hn > 50 && head[0] == 0x89 && head[49] < 40 &&
                  head[50] < 40 && head[51] < 40,
              "frame corner pixel is dark (near-black)");
    }

    printf("nav_touch_state_test %s %d/%d\n",
           failures ? "FAIL" : "PASS", checks - failures, checks);
    return failures ? 1 : 0;
}
