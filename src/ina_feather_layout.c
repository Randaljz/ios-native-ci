/* Clean-room Feather full-screen layout. See ina_feather_layout.h.
 * Layout (440x956 guest points, SwiftUI grouped-list idiom):
 *   large title (scale 6 = 42pt cap height) at the top, a white
 *   rounded list card filling the space down to the tab bar with a
 *   centred empty state (drawn icon, heading, subtitle) and one big
 *   primary action (>=64pt), then a bottom tab bar (104pt) with a
 *   drawn icon above a fit-rendered label per tab and a home pill.
 * The frame is the whole screen: the Android host shows it immersive
 * full-screen, it is not a thumbnail under host buttons. */
#include "ina_feather_layout.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const InaTLColor COL_BG = {0, 0, 0, 255};
static const InaTLColor COL_CARD = {28, 28, 30, 255};
static const InaTLColor COL_INK = {255, 255, 255, 255};
static const InaTLColor COL_GRAY = {152, 152, 159, 255};
static const InaTLColor COL_BLUE = {191, 90, 242, 255};
static const InaTLColor COL_WHITE = {255, 255, 255, 255};
static const InaTLColor COL_HAIR = {44, 44, 46, 255};

/* ---------------- label decoding ---------------- */
int ina_feather_is_human_label(const char *s) {
    if (!s || !*s) return 0;
    int letters = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '.') return 0; /* dotted = system-image name */
        if (*p < 0x20 || *p == 0x7f) return 0;
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) letters++;
    }
    return letters >= 2;
}
const char *ina_feather_label_for_system_image(const char *image) {
    if (!image || !*image) return "";
    if (strstr(image, "globe")) return "Sources";
    if (strstr(image, "square.grid") || strstr(image, "books") ||
        strstr(image, "rectangle.stack") || strstr(image, "archivebox"))
        return "Library";
    if (strstr(image, "gear")) return "Settings";
    if (strstr(image, "signature") || strstr(image, "seal") ||
        strstr(image, "key") || strstr(image, "checkmark.shield") ||
        strstr(image, "person.badge") || strstr(image, "lock"))
        return "Certificates";
    if (strstr(image, "house")) return "Home";
    if (strstr(image, "magnifyingglass")) return "Search";
    return "";
}

static const struct { const char *title; const char *image; }
CANONICAL[4] = {
    {"Sources", "globe.desk"},
    {"Library", "square.grid.2x2"},
    {"Certificates", "signature"},
    {"Settings", "gearshape.2"},
};

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!cap) return;
    size_t n = src ? strlen(src) : 0;
    if (n >= cap) n = cap - 1;
    memcpy(dst, src ? src : "", n);
    dst[n] = 0;
}

int ina_feather_normalize(const char *title, const char *action,
                          const InaFeatherTabInput *tabs, int tab_count,
                          InaFeatherLayout *out) {
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    out->selected_index = -1;

    /* Decode captured tabs: human title wins, dotted names map. */
    struct { char title[64]; char image[64]; } got[INA_FEATHER_MAX_TABS];
    int got_n = 0;
    for (int i = 0; tabs && i < tab_count && got_n < INA_FEATHER_MAX_TABS; i++) {
        const char *label = ina_feather_is_human_label(tabs[i].title)
            ? tabs[i].title
            : ina_feather_label_for_system_image(
                  tabs[i].system_image && tabs[i].system_image[0]
                      ? tabs[i].system_image : tabs[i].title);
        if (!label || !*label) continue;
        int dup = -1;
        for (int j = 0; j < got_n; j++)
            if (!strcmp(got[j].title, label)) dup = j;
        if (dup >= 0) {
            if (!got[dup].image[0] && tabs[i].system_image)
                copy_str(got[dup].image, sizeof(got[dup].image),
                         tabs[i].system_image);
            continue;
        }
        copy_str(got[got_n].title, sizeof(got[got_n].title), label);
        copy_str(got[got_n].image, sizeof(got[got_n].image),
                 tabs[i].system_image ? tabs[i].system_image : "");
        got_n++;
    }

    /* Canonical four first (captured image kept), extras after. */
    int n = 0;
    for (int c = 0; c < 4; c++) {
        copy_str(out->tabs[n].title, sizeof(out->tabs[n].title),
                 CANONICAL[c].title);
        copy_str(out->tabs[n].system_image,
                 sizeof(out->tabs[n].system_image), CANONICAL[c].image);
        for (int j = 0; j < got_n; j++)
            if (!strcmp(got[j].title, CANONICAL[c].title) && got[j].image[0])
                copy_str(out->tabs[n].system_image,
                         sizeof(out->tabs[n].system_image), got[j].image);
        n++;
    }
    for (int j = 0; j < got_n && n < INA_FEATHER_MAX_TABS; j++) {
        int canonical = 0;
        for (int c = 0; c < 4; c++)
            if (!strcmp(got[j].title, CANONICAL[c].title)) canonical = 1;
        if (canonical) continue;
        copy_str(out->tabs[n].title, sizeof(out->tabs[n].title), got[j].title);
        copy_str(out->tabs[n].system_image,
                 sizeof(out->tabs[n].system_image), got[j].image);
        n++;
    }
    out->tab_count = n;

    /* Title/selection: a real section title selects its tab; the
     * scene fallback "Feather" (or garbage) means the Sources list
     * the guest actually built, so select Sources. */
    const char *want = ina_feather_is_human_label(title) ? title : "Sources";
    if (!strcmp(want, "Feather")) want = "Sources";
    for (int i = 0; i < n; i++)
        if (!strcmp(out->tabs[i].title, want)) out->selected_index = i;
    if (out->selected_index < 0) {
        out->selected_index = 0; /* Sources */
        want = out->tabs[0].title;
    }
    copy_str(out->title, sizeof(out->title), want);
    for (int i = 0; i < n; i++)
        out->tabs[i].selected = i == out->selected_index;

    /* Primary action: captured human label wins unless it is a tab
     * label or an image name; otherwise the section's add action. */
    const char *act = NULL;
    if (ina_feather_is_human_label(action)) {
        act = action;
        for (int i = 0; i < n; i++)
            if (!strcmp(out->tabs[i].title, action)) act = NULL;
    }
    if (!act) {
        if (!strcmp(out->title, "Sources")) act = "Add Source";
        else if (!strcmp(out->title, "Certificates")) act = "Add Certificate";
        else if (!strcmp(out->title, "Library")) act = "Import";
        else act = "Add";
    }
    copy_str(out->action, sizeof(out->action), act);
    return n;
}

/* ---------------- drawing primitives ---------------- */
static void px(InaTLFramebuffer *fb, int x, int y, InaTLColor c) {
    if (x < 0 || y < 0 || x >= fb->width || y >= fb->height) return;
    unsigned char *p = fb->pixels + ((size_t)y * fb->width + x) * 4;
    p[0] = c.r; p[1] = c.g; p[2] = c.b; p[3] = 255;
}
static void fill(InaTLFramebuffer *fb, int x, int y, int w, int h, int r,
                 InaTLColor c) {
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) {
            int dx = i < x + r ? x + r - i
                     : (i >= x + w - r ? i - (x + w - r - 1) : 0);
            int dy = j < y + r ? y + r - j
                     : (j >= y + h - r ? j - (y + h - r - 1) : 0);
            if (dx && dy && dx * dx + dy * dy > r * r) continue;
            px(fb, i, j, c);
        }
}
static void line(InaTLFramebuffer *fb, int x0, int y0, int x1, int y1,
                 int thick, InaTLColor c) {
    int steps = abs(x1 - x0) > abs(y1 - y0) ? abs(x1 - x0) : abs(y1 - y0);
    if (!steps) steps = 1;
    for (int i = 0; i <= steps; i++) {
        int x = x0 + (x1 - x0) * i / steps, y = y0 + (y1 - y0) * i / steps;
        fill(fb, x - thick / 2, y - thick / 2, thick, thick, 0, c);
    }
}
static void ring(InaTLFramebuffer *fb, int cx, int cy, int r, int thick,
                 InaTLColor c) {
    for (int j = cy - r - thick; j <= cy + r + thick; j++)
        for (int i = cx - r - thick; i <= cx + r + thick; i++) {
            int d2 = (i - cx) * (i - cx) + (j - cy) * (j - cy);
            if (d2 <= r * r && d2 >= (r - thick) * (r - thick))
                px(fb, i, j, c);
        }
}
static void disc(InaTLFramebuffer *fb, int cx, int cy, int r, InaTLColor c) {
    for (int j = cy - r; j <= cy + r; j++)
        for (int i = cx - r; i <= cx + r; i++)
            if ((i - cx) * (i - cx) + (j - cy) * (j - cy) <= r * r)
                px(fb, i, j, c);
}

/* Drawn tab icon by label (image name only as a hint): the symbol
 * name itself is never rendered as text. Box is ~36x36 at (cx,cy). */
static void draw_icon(InaTLFramebuffer *fb, const char *label,
                      const char *image, int cx, int cy, InaTLColor c) {
    const char *kind = label;
    if (!kind || !*kind) kind = ina_feather_label_for_system_image(image);
    if (!strcmp(kind, "Library")) {
        for (int j = 0; j < 2; j++)
            for (int i = 0; i < 2; i++)
                fill(fb, cx - 17 + i * 19, cy - 17 + j * 19, 15, 15, 4, c);
    } else if (!strcmp(kind, "Settings")) {
        static const int d[8][2] = {{1,0},{1,1},{0,1},{-1,1},
                                    {-1,0},{-1,-1},{0,-1},{1,-1}};
        for (int k = 0; k < 8; k++)
            line(fb, cx + d[k][0] * 11, cy + d[k][1] * 11,
                 cx + d[k][0] * 18, cy + d[k][1] * 18, 6, c);
        ring(fb, cx, cy, 12, 5, c);
        disc(fb, cx, cy, 4, c);
    } else if (!strcmp(kind, "Certificates")) {
        /* seal: ring + check + two ribbons */
        ring(fb, cx, cy - 4, 14, 4, c);
        line(fb, cx - 7, cy - 4, cx - 2, cy + 2, 4, c);
        line(fb, cx - 2, cy + 2, cx + 8, cy - 10, 4, c);
        line(fb, cx - 8, cy + 8, cx - 12, cy + 19, 5, c);
        line(fb, cx + 8, cy + 8, cx + 12, cy + 19, 5, c);
    } else if (!strcmp(kind, "Home")) {
        line(fb, cx - 17, cy - 2, cx, cy - 17, 5, c);
        line(fb, cx, cy - 17, cx + 17, cy - 2, 5, c);
        fill(fb, cx - 12, cy - 2, 24, 18, 2, c);
    } else if (!strcmp(kind, "Search")) {
        ring(fb, cx - 4, cy - 4, 12, 5, c);
        line(fb, cx + 5, cy + 5, cx + 16, cy + 16, 6, c);
    } else { /* Sources / globe / default */
        ring(fb, cx, cy, 17, 3, c);
        line(fb, cx - 17, cy, cx + 17, cy, 3, c);
        line(fb, cx, cy - 17, cx, cy + 17, 3, c);
        ring(fb, cx, cy, 9, 2, c);
    }
}
static void draw_text_left(InaTLFramebuffer *fb, const char *text, int x,
                           int y, int scale, InaTLColor c, int bold) {
    InaTLNode node = ina_tl_text(text, scale, c);
    node.bold = bold;
    ina_tl_layout(&node, (InaTLRect){x, y,
                                     ina_tl_text_line_width(text, scale) + 2,
                                     7.0 * scale});
    ina_tl_render(&node, fb);
}

/* ---------------- frame ---------------- */
int ina_feather_render_fb(InaTLFramebuffer *fb, const char *title,
                          const char *action,
                          const InaFeatherTabInput *tabs, int tab_count,
                          InaFeatherLayout *out) {
    if (!fb || !fb->pixels || fb->width < 200 || fb->height < 400) return 0;
    InaFeatherLayout lay;
    int n = ina_feather_normalize(title, action, tabs, tab_count, &lay);
    const int W = fb->width, H = fb->height;
    const int bar_h = 104, bar_y = H - bar_h;
    ina_tl_fb_fill(fb, COL_BG);

    /* Large navigation title + trailing add affordance. */
    int title_scale = 6;
    double tw = ina_tl_text_line_width(lay.title, title_scale);
    if (tw > W - 110) title_scale = 5;
    lay.title_frame = (InaTLRect){20, 52,
                                 ina_tl_text_line_width(lay.title, title_scale),
                                 7.0 * title_scale};
    draw_text_left(fb, lay.title, 20, 52, title_scale, COL_INK, 1);
    disc(fb, W - 42, 73, 21, COL_CARD);
    line(fb, W - 42, 63, W - 42, 83, 4, COL_BLUE);
    line(fb, W - 52, 73, W - 32, 73, 4, COL_BLUE);

    /* Empty grouped list: card fills down to the tab bar. */
    int card_x = 16, card_y = 124, card_w = W - 32;
    int card_h = bar_y - card_y - 20;
    lay.card_frame = (InaTLRect){card_x, card_y, card_w, card_h};
    fill(fb, card_x, card_y, card_w, card_h, 24, COL_CARD);

    int cx = W / 2;
    int icon_cy = card_y + card_h / 2 - 110;
    /* big empty-state icon, same drawn glyph as the selected tab */
    {
        InaTLColor soft = {152, 152, 159, 255};
        /* scale the 36pt icon up by drawing it twice-offset is ugly;
           draw a large variant for the common kinds */
        const char *sel = lay.tabs[lay.selected_index].title;
        if (!strcmp(sel, "Sources")) {
            ring(fb, cx, icon_cy, 38, 5, soft);
            line(fb, cx - 38, icon_cy, cx + 38, icon_cy, 4, soft);
            line(fb, cx, icon_cy - 38, cx, icon_cy + 38, 4, soft);
            ring(fb, cx, icon_cy, 20, 3, soft);
        } else {
            draw_icon(fb, sel, lay.tabs[lay.selected_index].system_image,
                      cx, icon_cy, soft);
        }
    }
    char heading[96], sub[128];
    snprintf(heading, sizeof(heading), "No %s Yet", lay.title);
    if (!strcmp(lay.title, "Sources"))
        snprintf(sub, sizeof(sub), "Sources you add will appear here.");
    else if (!strcmp(lay.title, "Certificates"))
        snprintf(sub, sizeof(sub), "Certificates you add will appear here.");
    else if (!strcmp(lay.title, "Library"))
        snprintf(sub, sizeof(sub), "Apps you import will appear here.");
    else
        snprintf(sub, sizeof(sub), "Nothing here yet.");
    ina_tl_render_text_fit(fb, heading, cx, icon_cy + 62, card_w - 48, 4,
                           COL_INK, 1);
    ina_tl_render_text_fit(fb, sub, cx, icon_cy + 104, card_w - 56, 2,
                           COL_GRAY, 0);

    /* Primary action: proper big button inside the card. */
    int btn_w = W - 120, btn_h = 68;
    int btn_x = (W - btn_w) / 2, btn_y = icon_cy + 150;
    lay.action_frame = (InaTLRect){btn_x, btn_y, btn_w, btn_h};
    fill(fb, btn_x, btn_y, btn_w, btn_h, 16, COL_BLUE);
    ina_tl_render_text_fit(fb, lay.action, cx, btn_y + (btn_h - 21) / 2,
                           btn_w - 32, 3, COL_WHITE, 1);

    /* Bottom tab bar: drawn icon + label, selected in blue. */
    lay.tabbar_frame = (InaTLRect){0, bar_y, W, bar_h};
    fill(fb, 0, bar_y, W, bar_h, 0, COL_CARD);
    fill(fb, 0, bar_y, W, 1, 0, COL_HAIR);
    for (int i = 0; i < n; i++) {
        int slot_x = i * W / n, slot_w = (i + 1) * W / n - slot_x;
        int tcx = slot_x + slot_w / 2;
        InaTLColor c = lay.tabs[i].selected ? COL_BLUE : COL_GRAY;
        lay.tabs[i].frame = (InaTLRect){slot_x, bar_y, slot_w, bar_h};
        lay.tabs[i].label_scale = 2;
        draw_icon(fb, lay.tabs[i].title, lay.tabs[i].system_image,
                  tcx, bar_y + 34, c);
        lay.tabs[i].label_width = ina_tl_render_text_fit(
            fb, lay.tabs[i].title, tcx, bar_y + 60, slot_w - 8, 2, c,
            lay.tabs[i].selected);
    }
    /* home indicator pill */
    fill(fb, cx - 67, H - 15, 134, 5, 2, COL_INK);

    if (out) *out = lay;
    return n;
}

static void json_escape(FILE *f, const char *s) {
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') fprintf(f, "\\%c", *s);
        else if ((unsigned char)*s < 0x20) fprintf(f, "\\u%04x", *s);
        else fputc(*s, f);
    }
}
int ina_feather_render_png(const char *path, const char *title,
                           const char *action,
                           const InaFeatherTabInput *tabs, int tab_count,
                           InaFeatherLayout *out) {
    if (!path || !*path) return 0;
    InaTLFramebuffer fb = {0};
    if (!ina_tl_fb_create(&fb, INA_FEATHER_WIDTH, INA_FEATHER_HEIGHT, COL_BG))
        return 0;
    InaFeatherLayout lay;
    int n = ina_feather_render_fb(&fb, title, action, tabs, tab_count, &lay);
    int ok = n > 0 && ina_tl_fb_write_png(&fb, path);
    ina_tl_fb_free(&fb);
    if (!ok) return 0;
    /* Hit rects beside the PNG for the Android host. */
    char hits[512];
    snprintf(hits, sizeof(hits), "%s", path);
    char *slash = strrchr(hits, '/');
    snprintf(slash ? slash + 1 : hits,
             sizeof(hits) - (slash ? (size_t)(slash + 1 - hits) : 0),
             "frame-hits.json");
    FILE *hf = fopen(hits, "w");
    if (hf) {
        fprintf(hf, "{\"width\":%d,\"height\":%d,\"hits\":[",
                INA_FEATHER_WIDTH, INA_FEATHER_HEIGHT);
        fprintf(hf, "{\"label\":\"");
        json_escape(hf, lay.action);
        fprintf(hf, "\",\"kind\":\"button\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}",
                (int)lay.action_frame.x, (int)lay.action_frame.y,
                (int)lay.action_frame.w, (int)lay.action_frame.h);
        for (int i = 0; i < lay.tab_count; i++) {
            fprintf(hf, ",{\"label\":\"");
            json_escape(hf, lay.tabs[i].title);
            fprintf(hf,
                    "\",\"kind\":\"tab\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}",
                    (int)lay.tabs[i].frame.x, (int)lay.tabs[i].frame.y,
                    (int)lay.tabs[i].frame.w, (int)lay.tabs[i].frame.h);
        }
        fprintf(hf, "]}\n");
        fclose(hf);
    }
    if (out) *out = lay;
    return n;
}
