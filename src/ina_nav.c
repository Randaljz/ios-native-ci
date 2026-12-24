/* Scene-layer navigation state: see ina_nav.h for scope/honesty note.
   Clean-room, ours. No Apple code. */
#define _GNU_SOURCE
#include "ina_nav.h"
#include "ina_text_layout.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Reference order (Feather normal UI): Sources, Library,
   Certificates, Settings; Sources selected first. */
static const InaNavTab kDefaultTabs[] = {
    {"Sources", "globe"},
    {"Library", "square.grid.2x2"},
    {"Certificates", "signature"},
    {"Settings", "gearshape"},
};

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!cap) return;
    if (!src) src = "";
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}

void ina_nav_init(InaNavState *nav, const InaNavTab *tabs, int tab_count,
                  const char *action_label, const char *state_path) {
    memset(nav, 0, sizeof(*nav));
    if (!tabs || tab_count <= 0) {
        tabs = kDefaultTabs;
        tab_count = (int)(sizeof(kDefaultTabs) / sizeof(kDefaultTabs[0]));
    }
    if (tab_count > INA_NAV_MAX_TABS) tab_count = INA_NAV_MAX_TABS;
    for (int i = 0; i < tab_count; i++) {
        copy_str(nav->tabs[i].title, sizeof(nav->tabs[i].title),
                 tabs[i].title);
        copy_str(nav->tabs[i].image, sizeof(nav->tabs[i].image),
                 tabs[i].image);
    }
    nav->tab_count = tab_count;
    /* Canonical Feather order regardless of capture order, Sources
       selected first (persisted selection below may override). */
    {
        InaNavTab ordered[INA_NAV_MAX_TABS];
        int on = 0;
        for (int c = 0; c < 4; c++)
            for (int i = 0; i < tab_count; i++)
                if (!strcmp(nav->tabs[i].title, kDefaultTabs[c].title))
                    ordered[on++] = nav->tabs[i];
        for (int i = 0; i < tab_count; i++) {
            int canon = 0;
            for (int c = 0; c < 4; c++)
                if (!strcmp(nav->tabs[i].title, kDefaultTabs[c].title))
                    canon = 1;
            if (!canon) ordered[on++] = nav->tabs[i];
        }
        for (int i = 0; i < on; i++) nav->tabs[i] = ordered[i];
    }
    nav->selected = 0;
    for (int i = 0; i < tab_count; i++)
        if (!strcmp(nav->tabs[i].title, "Sources")) nav->selected = i;
    copy_str(nav->action_label, sizeof(nav->action_label),
             action_label && action_label[0] ? action_label : "Add Source");
    if (state_path && state_path[0]) {
        copy_str(nav->state_path, sizeof(nav->state_path), state_path);
    } else {
        const char *env = getenv("INA_NAV_STATE_PATH");
        const char *home = getenv("HOME");
        if (env && env[0])
            copy_str(nav->state_path, sizeof(nav->state_path), env);
        else if (home && home[0])
            snprintf(nav->state_path, sizeof(nav->state_path),
                     "%s/ina-nav-state.txt", home);
    }
    ina_touch_state_init(&nav->touch);
    ina_nav_load(nav);
}

const char *ina_nav_selected_title(const InaNavState *nav) {
    if (nav->selected < 0 || nav->selected >= nav->tab_count) return "";
    return nav->tabs[nav->selected].title;
}

int ina_nav_selected_is_sources(const InaNavState *nav) {
    return !strcmp(ina_nav_selected_title(nav), "Sources");
}

void ina_nav_layout(const InaNavState *nav, InaNavLayout *out) {
    memset(out, 0, sizeof(*out));
    int bar_y = INA_NAV_HEIGHT - 112;
    out->tab_bar = (InaRect){{0, bar_y}, {INA_NAV_WIDTH, 112}};
    int n = nav->tab_count > 0 ? nav->tab_count : 1;
    double tw = (double)INA_NAV_WIDTH / n;
    for (int i = 0; i < nav->tab_count; i++)
        out->tabs[i] = (InaRect){{i * tw, bar_y}, {tw, 112}};
    /* Content card grows with the Sources list; the Add Source button
       sits under the last row (fixed at y=248 when the list is empty,
       matching the rect the previous renderer published). */
    int rows = ina_nav_selected_is_sources(nav) ? nav->source_count : 0;
    if (rows > 8) rows = 8;
    int is_library = !strcmp(ina_nav_selected_title(nav), "Library");
    double card_y = is_library ? 176 : 140;
    double card_h = is_library ? 560 : (rows ? 56 + rows * 56 : 300);
    if (card_h > 620) card_h = 620;
    out->card = (InaRect){{20, card_y}, {400, card_h}};
    out->has_action = ina_nav_selected_is_sources(nav);
    double btn_y = rows ? card_y + card_h + 20 : 372;
    out->action = (InaRect){{40, btn_y}, {360, 64}};
    /* iOS-style bottom sheet. */
    out->sheet = (InaRect){{0, 420}, {440, 536}};
    out->field = (InaRect){{24, 548}, {392, 60}};
    out->add = (InaRect){{24, 648}, {188, 60}};
    out->cancel = (InaRect){{228, 648}, {188, 60}};
}

/* Hit ids: 1..tab_count = tab, then fixed ids for controls. */
enum { HIT_ACTION = 100, HIT_FIELD = 101, HIT_ADD = 102, HIT_CANCEL = 103,
       HIT_OUTSIDE_SHEET = 104 };

static int hit_at(const InaNavState *nav, double x, double y) {
    InaNavLayout l;
    ina_nav_layout(nav, &l);
    InaPoint p = {x, y};
    if (nav->sheet_open) {
        if (ina_rect_contains_point(l.add, p)) return HIT_ADD;
        if (ina_rect_contains_point(l.cancel, p)) return HIT_CANCEL;
        if (ina_rect_contains_point(l.field, p)) return HIT_FIELD;
        if (!ina_rect_contains_point(l.sheet, p)) return HIT_OUTSIDE_SHEET;
        return 0;
    }
    if (l.has_action && ina_rect_contains_point(l.action, p))
        return HIT_ACTION;
    for (int i = 0; i < nav->tab_count; i++)
        if (ina_rect_contains_point(l.tabs[i], p)) return i + 1;
    return 0;
}

static int activate(InaNavState *nav, int hit) {
    if (hit >= 1 && hit <= nav->tab_count) {
        if (nav->selected == hit - 1) return INA_NAV_NONE;
        nav->selected = hit - 1;
        ina_nav_save(nav);
        return INA_NAV_TAB_CHANGED;
    }
    switch (hit) {
    case HIT_ACTION:
        nav->sheet_open = 1;
        nav->draft[0] = 0;
        nav->error[0] = 0;
        return INA_NAV_SHEET_OPENED;
    case HIT_CANCEL:
    case HIT_OUTSIDE_SHEET:
        nav->sheet_open = 0;
        nav->draft[0] = 0;
        nav->error[0] = 0;
        return INA_NAV_SHEET_CLOSED;
    case HIT_FIELD:
        return INA_NAV_FIELD_TAPPED;
    case HIT_ADD:
        return ina_nav_submit(nav, NULL);
    default:
        return INA_NAV_NONE;
    }
}

int ina_nav_touch(InaNavState *nav, const InaTouchEvent *event) {
    if (!nav || !event) return INA_NAV_NONE;
    if (event->phase == INA_TOUCH_PHASE_BEGAN) {
        int hit = hit_at(nav, event->x, event->y);
        InaTouchTrack snap;
        if (ina_touch_state_begin(&nav->touch, event, NULL, hit != 0, 1,
                                  &snap) == INA_TOUCH_IGNORED)
            return INA_NAV_NONE;
        nav->touch_hit = hit;
        return INA_NAV_NONE;
    }
    int hit = hit_at(nav, event->x, event->y);
    InaTouchTrack snap;
    int outcome = ina_touch_state_update(&nav->touch, event,
                                         hit == nav->touch_hit && hit != 0,
                                         &snap);
    if (outcome == INA_TOUCH_ENDED_INSIDE) {
        int captured = nav->touch_hit;
        nav->touch_hit = 0;
        return activate(nav, captured);
    }
    if (outcome == INA_TOUCH_ENDED_OUTSIDE ||
        outcome == INA_TOUCH_CANCELLED)
        nav->touch_hit = 0;
    return INA_NAV_NONE;
}

int ina_nav_tap(InaNavState *nav, double x, double y) {
    InaTouchEvent down = {1, INA_TOUCH_PHASE_BEGAN, x, y, 0, 0};
    InaTouchEvent up = {1, INA_TOUCH_PHASE_ENDED, x, y, 0, 0};
    ina_nav_touch(nav, &down);
    return ina_nav_touch(nav, &up);
}

void ina_nav_set_draft(InaNavState *nav, const char *text) {
    copy_str(nav->draft, sizeof(nav->draft), text);
    nav->error[0] = 0;
}

int ina_nav_url_valid(const char *url) {
    if (!url) return 0;
    while (isspace((unsigned char)*url)) url++;
    size_t len = strlen(url);
    while (len && isspace((unsigned char)url[len - 1])) len--;
    if (len < 10 || len >= INA_NAV_URL_CAP) return 0;
    const char *host;
    if (!strncmp(url, "https://", 8)) host = url + 8;
    else if (!strncmp(url, "http://", 7)) host = url + 7;
    else return 0;
    size_t host_len = 0;
    int dot = 0;
    while (host[host_len] && host[host_len] != '/' &&
           host[host_len] != '?' && host[host_len] != '#') {
        unsigned char c = (unsigned char)host[host_len];
        if (isspace(c) || c == '"' || c == '\'') return 0;
        if (c == '.') dot = 1;
        host_len++;
    }
    if (host_len < 3) return 0;
    if (!dot && strncmp(host, "localhost", 9)) return 0;
    for (size_t i = 0; i < len; i++)
        if (isspace((unsigned char)url[i])) return 0;
    return 1;
}

int ina_nav_submit(InaNavState *nav, const char *url) {
    const char *candidate = url && url[0] ? url : nav->draft;
    char trimmed[INA_NAV_URL_CAP];
    copy_str(trimmed, sizeof(trimmed), candidate);
    char *s = trimmed;
    while (isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len && isspace((unsigned char)s[len - 1])) s[--len] = 0;
    if (!ina_nav_url_valid(s)) {
        copy_str(nav->error, sizeof(nav->error),
                 "Enter a valid http(s) URL");
        return INA_NAV_INVALID_URL;
    }
    for (int i = 0; i < nav->source_count; i++)
        if (!strcmp(nav->sources[i], s)) {
            copy_str(nav->error, sizeof(nav->error),
                     "Source already added");
            return INA_NAV_INVALID_URL;
        }
    if (nav->source_count >= INA_NAV_MAX_SOURCES) {
        copy_str(nav->error, sizeof(nav->error), "Source list is full");
        return INA_NAV_INVALID_URL;
    }
    copy_str(nav->sources[nav->source_count],
             sizeof(nav->sources[0]), s);
    nav->source_count++;
    nav->sheet_open = 0;
    nav->draft[0] = 0;
    nav->error[0] = 0;
    ina_nav_save(nav);
    return INA_NAV_SOURCE_ADDED;
}

int ina_nav_save(const InaNavState *nav) {
    if (!nav->state_path[0]) return 0;
    char tmp[560];
    snprintf(tmp, sizeof(tmp), "%s.tmp", nav->state_path);
    FILE *f = fopen(tmp, "w");
    if (!f) return 0;
    fprintf(f, "ina-nav/1\nselected=%s\n", ina_nav_selected_title(nav));
    for (int i = 0; i < nav->source_count; i++)
        fprintf(f, "source=%s\n", nav->sources[i]);
    if (fclose(f) != 0) return 0;
    return rename(tmp, nav->state_path) == 0;
}

int ina_nav_load(InaNavState *nav) {
    if (!nav->state_path[0]) return 0;
    FILE *f = fopen(nav->state_path, "r");
    if (!f) return 0;
    char line[INA_NAV_URL_CAP + 16];
    int loaded = 0;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "selected=", 9)) {
            for (int i = 0; i < nav->tab_count; i++)
                if (!strcmp(nav->tabs[i].title, line + 9))
                    nav->selected = i;
            loaded = 1;
        } else if (!strncmp(line, "source=", 7) &&
                   ina_nav_url_valid(line + 7) &&
                   nav->source_count < INA_NAV_MAX_SOURCES) {
            int dup = 0;
            for (int i = 0; i < nav->source_count; i++)
                if (!strcmp(nav->sources[i], line + 7)) dup = 1;
            if (!dup) {
                copy_str(nav->sources[nav->source_count],
                         sizeof(nav->sources[0]), line + 7);
                nav->source_count++;
            }
            loaded = 1;
        }
    }
    fclose(f);
    return loaded;
}

/* ---- rendering (our renderer, guest-captured labels) ---- */

static void px(InaTLFramebuffer *fb, int x, int y, InaTLColor c) {
    if (x < 0 || y < 0 || x >= fb->width || y >= fb->height) return;
    unsigned char *p = fb->pixels + ((size_t)y * fb->width + x) * 4;
    p[0] = c.r; p[1] = c.g; p[2] = c.b; p[3] = 255;
}
static void fill(InaTLFramebuffer *fb, InaRect r, int rad, InaTLColor c) {
    int x = (int)r.origin.x, y = (int)r.origin.y;
    int w = (int)r.size.width, h = (int)r.size.height;
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) {
            int dx = i < x + rad ? x + rad - i
                     : (i >= x + w - rad ? i - (x + w - rad - 1) : 0);
            int dy = j < y + rad ? y + rad - j
                     : (j >= y + h - rad ? j - (y + h - rad - 1) : 0);
            if (dx && dy && dx * dx + dy * dy > rad * rad) continue;
            px(fb, i, j, c);
        }
}
static void draw_text(InaTLFramebuffer *fb, const char *text, int x, int y,
                      int scale, InaTLColor c, int bold) {
    InaTLNode n = ina_tl_text(text, scale, c);
    n.bold = bold;
    ina_tl_layout(&n, (InaTLRect){x, y,
                                  ina_tl_text_line_width(text, scale),
                                  7.0 * scale});
    ina_tl_render(&n, fb);
}
static void draw_centered(InaTLFramebuffer *fb, const char *text,
                          InaRect r, int scale, InaTLColor c, int bold) {
    int w = (int)ina_tl_text_line_width(text, scale);
    draw_text(fb, text, (int)(r.origin.x + (r.size.width - w) / 2),
              (int)(r.origin.y + (r.size.height - 7.0 * scale) / 2),
              scale, c, bold);
}
static void line(InaTLFramebuffer *fb, int x0, int y0, int x1, int y1,
                 int thick, InaTLColor c) {
    int steps = abs(x1 - x0) > abs(y1 - y0) ? abs(x1 - x0) : abs(y1 - y0);
    if (!steps) steps = 1;
    for (int i = 0; i <= steps; i++)
        fill(fb, (InaRect){{x0 + (x1 - x0) * i / steps - thick / 2,
                            y0 + (y1 - y0) * i / steps - thick / 2},
                           {thick, thick}}, 0, c);
}
static void circle(InaTLFramebuffer *fb, int cx, int cy, int r, int thick,
                   InaTLColor c) {
    for (int j = cy - r - thick; j <= cy + r + thick; j++)
        for (int i = cx - r - thick; i <= cx + r + thick; i++) {
            int d2 = (i - cx) * (i - cx) + (j - cy) * (j - cy);
            if (d2 <= r * r && d2 >= (r - thick) * (r - thick))
                px(fb, i, j, c);
        }
}
static void draw_icon(InaTLFramebuffer *fb, const char *image, int cx,
                      int cy, InaTLColor c) {
    if (image && (strstr(image, "square.grid") || strstr(image, "books"))) {
        for (int j = 0; j < 2; j++)
            for (int i = 0; i < 2; i++)
                fill(fb, (InaRect){{cx - 16 + i * 18, cy - 16 + j * 18},
                                   {14, 14}}, 3, c);
    } else if (image && strstr(image, "gear")) {
        circle(fb, cx, cy, 11, 4, c);
        for (int k = 0; k < 8; k++) {
            static const int d[8][2] = {{1,0},{1,1},{0,1},{-1,1},
                                        {-1,0},{-1,-1},{0,-1},{1,-1}};
            line(fb, cx + d[k][0] * 12, cy + d[k][1] * 12,
                 cx + d[k][0] * 18, cy + d[k][1] * 18, 5, c);
        }
        fill(fb, (InaRect){{cx - 3, cy - 3}, {7, 7}}, 3, c);
    } else if (image && (strstr(image, "signature") ||
                         strstr(image, "seal") || strstr(image, "key"))) {
        line(fb, cx - 18, cy + 8, cx - 8, cy - 12, 4, c);
        line(fb, cx - 8, cy - 12, cx + 2, cy + 8, 4, c);
        line(fb, cx + 2, cy + 8, cx + 12, cy - 8, 4, c);
        line(fb, cx - 18, cy + 16, cx + 18, cy + 16, 3, c);
    } else if (image && strstr(image, "magnifyingglass")) {
        circle(fb, cx - 4, cy - 4, 11, 4, c);
        line(fb, cx + 4, cy + 4, cx + 15, cy + 15, 5, c);
    } else { /* globe / default */
        circle(fb, cx, cy, 17, 3, c);
        line(fb, cx - 17, cy, cx + 17, cy, 3, c);
        line(fb, cx, cy - 17, cx, cy + 17, 3, c);
        circle(fb, cx, cy, 9, 2, c);
    }
}

static void json_escape(FILE *f, const char *s) {
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') fprintf(f, "\\%c", *s);
        else if ((unsigned char)*s < 32) fprintf(f, "\\u%04x", *s);
        else fputc(*s, f);
    }
}
static void write_hit(FILE *f, int *first, const char *label,
                      const char *kind, InaRect r) {
    fprintf(f, "%s{\"label\":\"", *first ? "" : ",");
    json_escape(f, label);
    fprintf(f, "\",\"kind\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}",
            kind, (int)r.origin.x, (int)r.origin.y,
            (int)r.size.width, (int)r.size.height);
    *first = 0;
}

/* Dark theme matching Feather's normal (dark) UI: black background,
   #1C1C1E grouped cards, white text, purple accent, dark tab bar.
   Smooth vector text comes from ina_text_layout. */
static const InaTLColor DK_BG = {0, 0, 0, 255};
static const InaTLColor DK_CARD = {28, 28, 30, 255};
static const InaTLColor DK_ELEV = {44, 44, 46, 255};
static const InaTLColor DK_TEXT = {255, 255, 255, 255};
static const InaTLColor DK_GRAY = {152, 152, 159, 255};
static const InaTLColor DK_ACCENT = {191, 90, 242, 255};
static const InaTLColor DK_HAIR = {44, 44, 46, 255};
static const InaTLColor DK_RED = {255, 69, 58, 255};
static const InaTLColor DK_GREEN = {48, 209, 88, 255};

static void draw_pill(InaTLFramebuffer *fb, const char *text, int right_x,
                      int cy, InaTLColor bg, InaTLColor fg) {
    int w = (int)ina_tl_text_line_width(text, 2) + 28;
    InaRect r = {{right_x - w, cy - 17}, {w, 34}};
    fill(fb, r, 17, bg);
    draw_centered(fb, text, r, 2, fg, 1);
}
/* One list row: icon tile, title, subtitle, optional pill, hairline. */
static void draw_row(InaTLFramebuffer *fb, int y, const char *tile_image,
                     InaTLColor tile_bg, const char *title,
                     const char *sub, const char *pill,
                     InaTLColor pill_bg, int hairline) {
    fill(fb, (InaRect){{36, y}, {56, 56}}, 14, tile_bg);
    draw_icon(fb, tile_image, 64, y + 28, DK_TEXT);
    draw_text(fb, title, 108, y + 4, 3, DK_TEXT, 1);
    if (sub && sub[0]) {
        /* Keep subtitle clear of the pill / card edge. */
        char shown[64];
        int max_w = pill && pill[0]
            ? 404 - ((int)ina_tl_text_line_width(pill, 2) + 28) - 140
            : 296;
        int max_chars = (int)(max_w / ina_tl_text_line_width("M", 2));
        if (max_chars < 4) max_chars = 4;
        snprintf(shown, sizeof(shown), "%.*s", max_chars, sub);
        draw_text(fb, shown, 108, y + 32, 2, DK_GRAY, 0);
    }
    if (pill && pill[0]) draw_pill(fb, pill, 404, y + 28, pill_bg, DK_TEXT);
    if (hairline)
        fill(fb, (InaRect){{108, y + 68}, {296, 1}}, 0, DK_HAIR);
}
static void draw_section(InaTLFramebuffer *fb, const char *title,
                         const char *count, int y) {
    draw_text(fb, title, 24, y, 3, DK_TEXT, 1);
    int w = (int)ina_tl_text_line_width(title, 3);
    draw_text(fb, count, 24 + w + 10, y + 6, 2, DK_GRAY, 0);
}

int ina_nav_render(InaNavState *nav, const char *frame_png_path) {
    InaTLFramebuffer fb = {0};
    if (!ina_tl_fb_create(&fb, INA_NAV_WIDTH, INA_NAV_HEIGHT, DK_BG))
        return 0;
    InaNavLayout l;
    ina_nav_layout(nav, &l);
    const char *title = ina_nav_selected_title(nav);
    int is_sources = ina_nav_selected_is_sources(nav);
    int is_library = !strcmp(title, "Library");

    /* Large title + trailing + (Sources: opens Add Source sheet via
       the same action rect below; drawn affordance like Feather). */
    draw_text(&fb, title, 24, 58, 5, DK_TEXT, 1);
    if (is_sources) {
        fill(&fb, (InaRect){{376, 52}, {44, 44}}, 22, DK_ELEV);
        line(&fb, 398, 64, 398, 84, 4, DK_TEXT);
        line(&fb, 388, 74, 408, 74, 4, DK_TEXT);
    }

    if (is_library) {
        /* Search field like the reference Library. */
        fill(&fb, (InaRect){{20, 116}, {400, 48}}, 12, DK_CARD);
        draw_icon(&fb, "magnifyingglass", 48, 140, DK_GRAY);
        draw_text(&fb, "Search", 76, 127, 3, DK_GRAY, 0);
        /* Signed / Imported sections. Honest counts: nothing is
           signed yet; the bundled Feather IPA is the one imported
           app actually present in this APK. */
        draw_section(&fb, "Signed", "0", 188);
        fill(&fb, (InaRect){{20, 228}, {400, 92}}, 16, DK_CARD);
        draw_row(&fb, 246, "signature", DK_ELEV, "No signed apps",
                 "Will appear here", "", DK_ELEV, 0);
        draw_section(&fb, "Imported", "1", 348);
        fill(&fb, (InaRect){{20, 388}, {400, 92}}, 16, DK_CARD);
        draw_row(&fb, 406, "globe", DK_ACCENT, "Feather",
                 "2.10.1", "Bundled",
                 DK_GREEN, 0);
    } else if (is_sources && nav->source_count > 0) {
        fill(&fb, l.card, 16, DK_CARD);
        int rows = nav->source_count > 8 ? 8 : nav->source_count;
        for (int i = 0; i < rows; i++) {
            int y = (int)l.card.origin.y + 16 + i * 72;
            const char *host = strstr(nav->sources[i], "://");
            host = host ? host + 3 : nav->sources[i];
            char label[64], sub[72];
            snprintf(label, sizeof(label), "%.*s",
                     (int)strcspn(host, "/"), host);
            snprintf(sub, sizeof(sub), "%.40s", nav->sources[i]);
            draw_row(&fb, y, "globe", DK_ACCENT, label, sub, "",
                     DK_ELEV, i + 1 < rows);
        }
        if (nav->source_count > rows) {
            char more[48];
            snprintf(more, sizeof(more), "+%d more",
                     nav->source_count - rows);
            draw_text(&fb, more, 108,
                      (int)l.card.origin.y + 16 + rows * 72 - 20, 2,
                      DK_GRAY, 0);
        }
    } else if (!strcmp(title, "Settings")) {
        fill(&fb, (InaRect){{20, 140}, {400, 236}}, 16, DK_CARD);
        draw_row(&fb, 156, "gearshape", DK_ELEV, "Appearance", "Dark",
                 "", DK_ELEV, 1);
        draw_row(&fb, 228, "signature", DK_ELEV, "Identity",
                 "iPhone 18 Pro Max", "", DK_ELEV, 1);
        draw_row(&fb, 300, "square.grid.2x2", DK_ELEV, "Runtime",
                 "Native (ina)", "", DK_ELEV, 0);
    } else {
        /* Sources empty / Certificates empty: centred empty state. */
        fill(&fb, l.card, 16, DK_CARD);
        int cx = INA_NAV_WIDTH / 2;
        draw_icon(&fb, is_sources ? "globe" : "signature", cx,
                  (int)l.card.origin.y + 84, DK_GRAY);
        char empty[96], sub[128];
        snprintf(empty, sizeof(empty), "No %s Yet", title);
        snprintf(sub, sizeof(sub), "%s you add will appear here.", title);
        ina_tl_render_text_fit(&fb, empty, cx,
                               (int)l.card.origin.y + 128, 352, 3,
                               DK_TEXT, 1);
        ina_tl_render_text_fit(&fb, sub, cx,
                               (int)l.card.origin.y + 162, 352, 2,
                               DK_GRAY, 0);
    }
    if (l.has_action) {
        fill(&fb, l.action, 14, DK_ACCENT);
        draw_centered(&fb, nav->action_label, l.action, 3, DK_TEXT, 1);
    }

    /* Bottom tab bar: dark, purple selected, gray unselected. */
    fill(&fb, l.tab_bar, 0, (InaTLColor){16, 16, 18, 255});
    fill(&fb, (InaRect){{0, l.tab_bar.origin.y}, {INA_NAV_WIDTH, 1}}, 0,
         DK_HAIR);
    for (int t = 0; t < nav->tab_count; t++) {
        int sel = t == nav->selected;
        InaTLColor c = sel ? DK_ACCENT : DK_GRAY;
        int cx = (int)(l.tabs[t].origin.x + l.tabs[t].size.width / 2);
        draw_icon(&fb, nav->tabs[t].image, cx,
                  (int)l.tab_bar.origin.y + 32, c);
        const char *label = nav->tabs[t].title;
        ina_tl_render_text_fit(&fb, label, cx,
                               (int)l.tab_bar.origin.y + 58,
                               l.tabs[t].size.width - 8, 2, c, sel);
    }
    /* home indicator */
    fill(&fb, (InaRect){{INA_NAV_WIDTH / 2 - 67, INA_NAV_HEIGHT - 14},
                        {134, 5}}, 2, DK_TEXT);

    if (nav->sheet_open) {
        for (int j = 0; j < fb.height; j++)
            for (int i = 0; i < fb.width; i++) {
                unsigned char *px = fb.pixels +
                    ((size_t)j * fb.width + i) * 4;
                px[0] = px[0] / 3; px[1] = px[1] / 3; px[2] = px[2] / 3;
            }
        fill(&fb, l.sheet, 24, DK_CARD);
        fill(&fb, (InaRect){{INA_NAV_WIDTH / 2 - 28, l.sheet.origin.y + 12},
                            {56, 5}}, 2, DK_ELEV);
        draw_text(&fb, nav->action_label, 24,
                  (int)l.sheet.origin.y + 36, 4, DK_TEXT, 1);
        draw_text(&fb, "Paste a source repository URL", 24,
                  (int)l.sheet.origin.y + 78, 2, DK_GRAY, 0);
        fill(&fb, l.field, 12, DK_ELEV);
        const char *shown = nav->draft[0] ? nav->draft
                                           : "https://example.com/repo.json";
        size_t slen = strlen(shown);
        if (slen > 30) shown += slen - 30;
        draw_text(&fb, shown, 40, (int)l.field.origin.y + 20, 2,
                  nav->draft[0] ? DK_TEXT : DK_GRAY, 0);
        if (nav->error[0])
            draw_text(&fb, nav->error, 24, (int)l.field.origin.y + 72, 2,
                      DK_RED, 0);
        fill(&fb, l.add, 14, DK_ACCENT);
        draw_centered(&fb, "Add", l.add, 3, DK_TEXT, 1);
        fill(&fb, l.cancel, 14, DK_ELEV);
        draw_centered(&fb, "Cancel", l.cancel, 3, DK_TEXT, 0);
    }
    int ok = ina_tl_fb_write_png(&fb, frame_png_path);
    /* UIKit lane writes a tiny placeholder to INA_FRAME_AFTER_PNG for
       SwiftUI guests; the nav frame is the real after-frame. */
    const char *after = getenv("INA_FRAME_AFTER_PNG");
    if (ok && after && after[0] && strcmp(after, frame_png_path))
        ina_tl_fb_write_png(&fb, after);
    ina_tl_fb_free(&fb);
    if (!ok) return 0;
    char hits[560];
    copy_str(hits, sizeof(hits), frame_png_path);
    char *slash = strrchr(hits, '/');
    snprintf(slash ? slash + 1 : hits,
             sizeof(hits) - (slash ? (size_t)(slash + 1 - hits) : 0),
             "frame-hits.json");
    FILE *hf = fopen(hits, "w");
    if (hf) {
        fprintf(hf, "{\"width\":%d,\"height\":%d,\"selected\":\"",
                INA_NAV_WIDTH, INA_NAV_HEIGHT);
        json_escape(hf, title);
        fprintf(hf, "\",\"sheet\":%s,\"sources\":%d,\"theme\":\"dark\","
                    "\"hits\":[",
                nav->sheet_open ? "true" : "false", nav->source_count);
        int first = 1;
        if (nav->sheet_open) {
            write_hit(hf, &first, "Source URL", "field", l.field);
            write_hit(hf, &first, "Add", "add", l.add);
            write_hit(hf, &first, "Cancel", "cancel", l.cancel);
        } else if (l.has_action) {
            write_hit(hf, &first, nav->action_label, "button", l.action);
        }
        for (int t = 0; t < nav->tab_count; t++)
            write_hit(hf, &first, nav->tabs[t].title, "tab", l.tabs[t]);
        fprintf(hf, "]}\n");
        fclose(hf);
    }
    fprintf(stderr,
            "[ina-nav] frame %dx%d -> %s tab=%s sheet=%d sources=%d\n",
            INA_NAV_WIDTH, INA_NAV_HEIGHT, frame_png_path, title,
            nav->sheet_open, nav->source_count);
    fflush(stderr);
    return 1;
}

static void announce(InaNavState *nav, int seq, int action) {
    printf("INA_FRAME_READY seq=%d action=%d tab=%s sheet=%d sources=%d\n",
           seq, action, ina_nav_selected_title(nav), nav->sheet_open,
           nav->source_count);
    fflush(stdout);
}

int ina_nav_session(const char *frame_png_path, const InaNavTab *tabs,
                    int tab_count, const char *action_label) {
    InaNavState nav;
    ina_nav_init(&nav, tabs, tab_count, action_label, NULL);
    int action = INA_NAV_NONE;
    const char *tap = getenv("INA_TAP");
    if (tap && tap[0]) {
        double x = 0, y = 0;
        if (sscanf(tap, "%lf,%lf", &x, &y) == 2)
            action = ina_nav_tap(&nav, x, y);
    }
    const char *add = getenv("INA_ADD_SOURCE_URL");
    if (add && add[0]) action = ina_nav_submit(&nav, add);
    if (!ina_nav_render(&nav, frame_png_path)) return 0;
    int seq = 0;
    announce(&nav, seq, action);
    const char *interactive = getenv("INA_INTERACTIVE");
    if (!interactive || strcmp(interactive, "1")) return 1;
    char line[INA_NAV_URL_CAP + 64];
    while (fgets(line, sizeof(line), stdin)) {
        line[strcspn(line, "\r\n")] = 0;
        action = INA_NAV_NONE;
        double x, y;
        if (!strcmp(line, "quit")) break;
        else if (sscanf(line, "tap %lf %lf", &x, &y) == 2)
            action = ina_nav_tap(&nav, x, y);
        else if (!strncmp(line, "draft ", 6))
            ina_nav_set_draft(&nav, line + 6);
        else if (!strncmp(line, "add ", 4))
            action = ina_nav_submit(&nav, line + 4);
        else if (!strcmp(line, "cancel") && nav.sheet_open)
            action = activate(&nav, HIT_CANCEL);
        else
            continue;
        if (!ina_nav_render(&nav, frame_png_path)) return 0;
        announce(&nav, ++seq, action);
    }
    return 1;
}
