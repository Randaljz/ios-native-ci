/* Host test: Feather full-screen layout (src/ina_feather_layout.c).
 * Covers label decoding (SF Symbol names are icons, never labels),
 * canonical tab order/completion, measured frames (large title, list
 * card to the tab bar, >=64pt action, tab labels fitting their slot),
 * and a real 440x956 dark PNG with purple action/selected pixels.
 *   cc -O2 -Wall -Wextra -Werror -o /tmp/feather_layout_test \
 *      tests/feather_layout_test.c src/ina_feather_layout.c \
 *      src/ina_text_layout.c -lm && /tmp/feather_layout_test out.png
 */
#include "../src/ina_feather_layout.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond, ...) do { \
    if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                   printf(__VA_ARGS__); printf("\n"); failures++; } \
    else { printf("ok: "); printf(__VA_ARGS__); printf("\n"); } \
} while (0)

int main(int argc, char **argv) {
    const char *png = argc > 1 ? argv[1] : "build/feather-440x956.png";

    /* --- decoding: dotted names map, human titles win --- */
    CHECK(!strcmp(ina_feather_label_for_system_image("globe.desk"), "Sources"),
          "globe.desk -> Sources");
    CHECK(!strcmp(ina_feather_label_for_system_image("square.grid.2x2"), "Library"),
          "square.grid.2x2 -> Library");
    CHECK(!strcmp(ina_feather_label_for_system_image("gearshape.2"), "Settings"),
          "gearshape.2 -> Settings");
    CHECK(!strcmp(ina_feather_label_for_system_image("signature"), "Certificates"),
          "signature -> Certificates");
    CHECK(!strcmp(ina_feather_label_for_system_image("key.fill"), "Certificates"),
          "key.fill -> Certificates");
    CHECK(ina_feather_is_human_label("Certificates") &&
          !ina_feather_is_human_label("globe.desk") &&
          !ina_feather_is_human_label(""),
          "human-label gate rejects dotted/empty");

    /* Captured like the guest: scrambled, titles missing/dotted,
       Certificates absent entirely, no action captured. */
    InaFeatherTabInput in[] = {
        {NULL, "gearshape.2"},
        {"globe.desk", "globe.desk"},
        {NULL, "square.grid.2x2"},
    };
    InaFeatherLayout lay;
    int n = ina_feather_render_png(png, "Sources", NULL, in, 3, &lay);
    CHECK(n == 4 && lay.tab_count == 4, "tabs completed to %d", lay.tab_count);
    CHECK(!strcmp(lay.tabs[0].title, "Sources") &&
          !strcmp(lay.tabs[1].title, "Library") &&
          !strcmp(lay.tabs[2].title, "Certificates") &&
          !strcmp(lay.tabs[3].title, "Settings"),
          "tab order %s/%s/%s/%s", lay.tabs[0].title, lay.tabs[1].title,
          lay.tabs[2].title, lay.tabs[3].title);
    for (int i = 0; i < lay.tab_count; i++)
        CHECK(!strchr(lay.tabs[i].title, '.'),
              "tab %d label has no dot: %s", i, lay.tabs[i].title);
    CHECK(lay.selected_index == 0 && lay.tabs[0].selected,
          "selected=Sources index %d", lay.selected_index);
    CHECK(!strcmp(lay.title, "Sources") && !strcmp(lay.action, "Add Source"),
          "title=%s action=%s", lay.title, lay.action);

    /* --- measured frames --- */
    printf("title frame %.0f,%.0f %.0fx%.0f | card %.0f,%.0f %.0fx%.0f | "
           "action %.0f,%.0f %.0fx%.0f | tabbar %.0f,%.0f %.0fx%.0f\n",
           lay.title_frame.x, lay.title_frame.y, lay.title_frame.w,
           lay.title_frame.h, lay.card_frame.x, lay.card_frame.y,
           lay.card_frame.w, lay.card_frame.h, lay.action_frame.x,
           lay.action_frame.y, lay.action_frame.w, lay.action_frame.h,
           lay.tabbar_frame.x, lay.tabbar_frame.y, lay.tabbar_frame.w,
           lay.tabbar_frame.h);
    CHECK(lay.title_frame.h >= 35, "large title height %.0f", lay.title_frame.h);
    CHECK(lay.card_frame.y > lay.title_frame.y + lay.title_frame.h &&
          lay.card_frame.y + lay.card_frame.h <= lay.tabbar_frame.y &&
          lay.card_frame.h > 500,
          "list card fills to tab bar h=%.0f", lay.card_frame.h);
    CHECK(lay.action_frame.h >= 64 && lay.action_frame.w >= 300 &&
          lay.action_frame.y >= lay.card_frame.y &&
          lay.action_frame.y + lay.action_frame.h <=
              lay.card_frame.y + lay.card_frame.h,
          "Add Source button %.0fx%.0f inside card",
          lay.action_frame.w, lay.action_frame.h);
    CHECK(lay.tabbar_frame.y + lay.tabbar_frame.h == 956 &&
          lay.tabbar_frame.w == 440,
          "tab bar at screen bottom %.0f+%.0f", lay.tabbar_frame.y,
          lay.tabbar_frame.h);
    for (int i = 0; i < lay.tab_count; i++) {
        printf("tab %d %-12s slot %.0f,%.0f %.0fx%.0f label_w=%.0f scale=%d\n",
               i, lay.tabs[i].title, lay.tabs[i].frame.x, lay.tabs[i].frame.y,
               lay.tabs[i].frame.w, lay.tabs[i].frame.h,
               lay.tabs[i].label_width, lay.tabs[i].label_scale);
        CHECK(lay.tabs[i].label_width <= lay.tabs[i].frame.w - 8 + 0.5 &&
              lay.tabs[i].label_width > 30,
              "tab %s label fits slot (%.0f <= %.0f)", lay.tabs[i].title,
              lay.tabs[i].label_width, lay.tabs[i].frame.w - 8);
    }
    /* Inter proportional: Certificates fits its 110pt slot naturally. */
    CHECK(ina_tl_text_line_width("Certificates", 2) <= 102 &&
          lay.tabs[2].label_width <= 102,
          "Certificates natural %.0f fits %.0f",
          ina_tl_text_line_width("Certificates", 2), lay.tabs[2].label_width);

    /* Human title + captured action win over fallbacks. */
    InaFeatherTabInput in2[] = {{"Certificates", "key.fill"}};
    InaFeatherLayout lay2;
    ina_feather_normalize("Certificates", "Add Certificate", in2, 1, &lay2);
    CHECK(lay2.selected_index == 2 && !strcmp(lay2.action, "Add Certificate") &&
          !strcmp(lay2.tabs[2].system_image, "key.fill"),
          "captured Certificates/key.fill kept, selected=%d", lay2.selected_index);

    /* --- PNG evidence --- */
    FILE *f = fopen(png, "rb");
    CHECK(f != NULL, "PNG exists %s", png);
    if (f) {
        unsigned char head[33] = {0};
        size_t got = fread(head, 1, sizeof(head), f);
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fclose(f);
        unsigned pw = (head[16] << 24) | (head[17] << 16) |
                      (head[18] << 8) | head[19];
        unsigned ph = (head[20] << 24) | (head[21] << 16) |
                      (head[22] << 8) | head[23];
        printf("PNG %s bytes=%ld dims=%ux%u\n", png, sz, pw, ph);
        CHECK(got == sizeof(head) && head[0] == 137 && head[1] == 'P' &&
              pw == 440 && ph == 956, "PNG IHDR 440x956");
    }
    /* Purple accent + dark background pixels. */
    InaTLFramebuffer fb = {0};
    CHECK(ina_tl_fb_create(&fb, 440, 956, (InaTLColor){0, 0, 0, 255}),
          "fb create");
    InaFeatherLayout lay3;
    ina_feather_render_fb(&fb, "Sources", "Add Source", in, 3, &lay3);
    long blue = ina_tl_fb_count_color(&fb, (InaTLColor){191, 90, 242, 255});
    long white = ina_tl_fb_count_color(&fb, (InaTLColor){0, 0, 0, 255});
    printf("pixels purple=%ld black=%ld checksum=%016llx\n", blue, white,
           (unsigned long long)ina_tl_fb_checksum(&fb));
    CHECK(blue > 15000, "purple action+selected pixels %ld", blue);
    CHECK(white > 50000, "black background pixels %ld", white);
    ina_tl_fb_free(&fb);

    printf(failures ? "RESULT: %d FAILURES\n" : "RESULT: ALL PASS\n", failures);
    return failures ? 1 : 0;
}
