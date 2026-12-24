/* Clean-room implementation. Real TrueType glyphs: Inter (OFL-1.1,
 * SF-like UI face) + Noto Emoji monochrome (OFL-1.1), rasterised by
 * stb_truetype (public domain/MIT, src/third_party). Hand-drawn stroke
 * glyphs remain only as fallback when font files are absent.
 * No Apple code/fonts/assets. Sources: assets/fonts/README.md. */
#define _POSIX_C_SOURCE 200809L
#include "ina_text_layout.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <limits.h>
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "third_party/stb_truetype.h"
#pragma GCC diagnostic pop

/* ---- vector stroke glyphs: polylines on a 4x6 grid (x 0..4, y 0..6,
 * lowercase x-height y 2..6, descenders to y 7). Points are two digits
 * "xy", '|' lifts the pen. Drawn with round caps + distance-based
 * anti-aliasing, so text is smooth like a real UI font, not blocks. */
static const char *stroke_for(char ch) {
    switch (ch) {
    case 'A': return "06 20 46|14 34";
    case 'B': return "00 06|00 30 41 32 03|03 33 45 36 06";
    case 'C': return "41 20 01 05 26 46";
    case 'D': return "00 06|00 30 42 44 36 06";
    case 'E': return "40 00 06 46|03 33";
    case 'F': return "40 00 06|03 33";
    case 'G': return "41 20 01 05 26 46 44 24";
    case 'H': return "00 06|40 46|03 43";
    case 'I': return "20 26|10 30|16 36";
    case 'J': return "40 45 36 16 05";
    case 'K': return "00 06|40 03 46";
    case 'L': return "00 06 46";
    case 'M': return "06 00 23 40 46";
    case 'N': return "06 00 46 40";
    case 'O': return "20 41 45 26 05 01 20";
    case 'P': return "06 00 30 41 32 03";
    case 'Q': return "20 41 45 26 05 01 20|24 46";
    case 'R': return "06 00 30 41 32 03|23 46";
    case 'S': return "41 20 01 12 33 44 36 16 05";
    case 'T': return "00 40|20 26";
    case 'U': return "00 05 16 36 45 40";
    case 'V': return "00 26 40";
    case 'W': return "00 16 23 36 40";
    case 'X': return "00 46|40 06";
    case 'Y': return "00 23 40|23 26";
    case 'Z': return "00 40 06 46";
    case 'a': return "44 32 12 03 05 16 36 44|42 46";
    case 'b': return "00 06|03 32 43 45 36 06";
    case 'c': return "42 22 03 05 26 45";
    case 'd': return "40 46|32 12 03 05 16 36 44";
    case 'e': return "03 43 42 32 12 03 05 26 45";
    case 'f': return "42 21 11 16|02 32";
    case 'g': return "42 22 03 05 16 36 44 48 36 16";
    case 'h': return "00 06|02 32 42 46";
    case 'i': return "22 26|21 21";
    case 'j': return "42 45 36 16|41 41";
    case 'k': return "00 06|42 03 46";
    case 'l': return "20 25 36";
    case 'm': return "02 06|02 32 22 26|22 42 46";
    case 'n': return "02 06|02 32 42 46";
    case 'o': return "22 42 45 26 05 03 22";
    case 'p': return "02 08|03 32 43 45 36 06";
    case 'q': return "42 48|32 12 03 05 16 36 44";
    case 'r': return "02 06|02 32 42";
    case 's': return "42 22 03 14 34 45 36 16 05";
    case 't': return "20 25 36|02 32";
    case 'u': return "02 05 16 36 45 42|42 46";
    case 'v': return "02 26 42";
    case 'w': return "02 16 23 36 42";
    case 'x': return "02 46|42 06";
    case 'y': return "02 24 42|24 18";
    case 'z': return "02 42 06 46";
    case '0': return "20 41 45 26 05 01 20";
    case '1': return "12 20 26|16 36";
    case '2': return "01 20 41 32 06 46";
    case '3': return "01 20 41 32 23 33 45 36 16 05";
    case '4': return "30 06 46|03 43";
    case '5': return "40 00 03 33 45 36 16 05";
    case '6': return "41 20 01 05 16 36 45 43 33 13 05";
    case '7': return "00 40 26";
    case '8': return "20 31 23 13 20|23 34 46 26 06 03 23";
    case '9': return "05 16 36 45 40|43 33 13 02 22 42";
    case ' ': return "";
    case '.': return "26 26";
    case ',': return "26 17";
    case '!': return "20 24|26 26";
    case '?': return "01 20 41 32 24|26 26";
    case ':': return "22 22|25 25";
    case ';': return "22 22|25 16";
    case '-': return "13 33";
    case '_': return "06 46";
    case '/': return "06 40";
    case '\\': return "00 46";
    case '@': return "32 12 03 05 26 46 44 34 33 24 25";
    case '(': return "31 12 03 05 16 35";
    case ')': return "11 32 43 45 36 15";
    case '[': return "31 11 16 36";
    case ']': return "11 31 36 16";
    case '{': return "31 12 13 03 13 15 36";
    case '}': return "11 32 33 43 33 35 16";
    case '\'': return "20 21";
    case '"': return "10 11|30 31";
    case '`': return "10 21";
    case '+': return "13 33|21 25";
    case '%': return "01 11 12 02 01|40 06|33 43 45 35 33";
    case '=': return "12 32|14 34";
    case '>': return "11 24 15";
    case '<': return "31 03 35";
    case '*': return "03 43|13 35|33 15";
    case '#': return "11 16|31 36|02 42|04 44";
    case '$': return "41 20 01 12 33 44 36 16 05|20 26";
    case '&': return "41 20 01 13 33 06 46|24 46";
    case '|': return "20 26";
    case '~': return "03 13 23 33 43";
    case '^': return "13 20 33";
    default:  return "00 40 46 06 00";
    }
}

/* Decode one UTF-8 codepoint; map common Latin-1 accents to base letter,
 * anything else unsupported becomes '?'. Returns bytes consumed (>=1). */
static int decode_glyph(const char *s, char *out) {
    unsigned char c = (unsigned char)s[0];
    if (c < 0x80) { *out = (char)c; return 1; }
    uint32_t cp; int n;
    if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 2; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 3; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; n = 4; }
    else { *out = '?'; return 1; }
    for (int i = 1; i < n; i++) {
        unsigned char t = (unsigned char)s[i];
        if ((t & 0xC0) != 0x80) { *out = '?'; return 1; }
        cp = (cp << 6) | (t & 0x3F);
    }
    if (cp >= 0xC0 && cp <= 0xC5) *out = 'A';
    else if (cp >= 0xE0 && cp <= 0xE5) *out = 'a';
    else if (cp >= 0xC8 && cp <= 0xCB) *out = 'E';
    else if (cp >= 0xE8 && cp <= 0xEB) *out = 'e';
    else if (cp >= 0xCC && cp <= 0xCF) *out = 'I';
    else if (cp >= 0xEC && cp <= 0xEF) *out = 'i';
    else if (cp >= 0xD2 && cp <= 0xD6) *out = 'O';
    else if (cp >= 0xF2 && cp <= 0xF6) *out = 'o';
    else if (cp >= 0xD9 && cp <= 0xDC) *out = 'U';
    else if (cp >= 0xF9 && cp <= 0xFC) *out = 'u';
    else if (cp == 0xD1) *out = 'N';
    else if (cp == 0xF1) *out = 'n';
    else if (cp == 0xC7) *out = 'C';
    else if (cp == 0xE7) *out = 'c';
    else if (cp == 0x2013 || cp == 0x2014) *out = '-';
    else if (cp == 0x2018 || cp == 0x2019) *out = '\'';
    else if (cp == 0x201C || cp == 0x201D) *out = '"';
    else if (cp == 0x2026) *out = '.';
    else *out = '?';
    return n;
}
static size_t glyph_count(const char *s, size_t len) {
    size_t n = 0, i = 0; char g;
    while (i < len && s[i]) { i += (size_t)decode_glyph(s + i, &g); n++; }
    return n;
}

/* ---- TrueType engine (Inter + Noto Emoji) ---- */
typedef struct { unsigned char *data; stbtt_fontinfo info; int ok; } InaFont;
static InaFont ina_font_regular, ina_font_semibold, ina_font_emoji;
static int ina_fonts_tried;
static unsigned char *read_whole(const char *path, long *len) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); return NULL; }
    unsigned char *b = malloc((size_t)n);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); fclose(f); return NULL; }
    fclose(f); if (len) *len = n; return b;
}
static int load_font(InaFont *font, const char *dir, const char *name) {
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    font->data = read_whole(path, NULL);
    if (!font->data) return 0;
    int off = stbtt_GetFontOffsetForIndex(font->data, 0);
    font->ok = off >= 0 && stbtt_InitFont(&font->info, font->data, off);
    return font->ok;
}
static void ina_fonts_load(void) {
    if (ina_fonts_tried) return;
    ina_fonts_tried = 1;
    char exe_dir[PATH_MAX] = "", cand[PATH_MAX];
    ssize_t k = readlink("/proc/self/exe", exe_dir, sizeof(exe_dir) - 1);
    if (k > 0) { exe_dir[k] = 0; char *slash = strrchr(exe_dir, '/'); if (slash) *slash = 0; }
    const char *env = getenv("INA_FONT_DIR");
    const char *dirs[6]; char d1[PATH_MAX], d2[PATH_MAX], d3[PATH_MAX];
    snprintf(d1, sizeof(d1), "%s/assets/fonts", exe_dir);
    snprintf(d2, sizeof(d2), "%s/../assets/fonts", exe_dir);
    snprintf(d3, sizeof(d3), "%s/fonts", exe_dir);
    dirs[0] = env; dirs[1] = "assets/fonts"; dirs[2] = d1; dirs[3] = d2;
    dirs[4] = d3; dirs[5] = "../assets/fonts";
    for (int i = 0; i < 6; i++) {
        if (!dirs[i] || !*dirs[i]) continue;
        snprintf(cand, sizeof(cand), "%s/Inter-Regular.ttf", dirs[i]);
        FILE *probe = fopen(cand, "rb");
        if (!probe) continue;
        fclose(probe);
        load_font(&ina_font_regular, dirs[i], "Inter-Regular.ttf");
        load_font(&ina_font_semibold, dirs[i], "Inter-SemiBold.ttf");
        load_font(&ina_font_emoji, dirs[i], "NotoEmoji-Regular.ttf");
        if (ina_font_regular.ok) return;
    }
}
static int decode_cp(const char *s, uint32_t *out) {
    unsigned char c = (unsigned char)s[0];
    if (c < 0x80) { *out = c; return 1; }
    uint32_t cp; int n;
    if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 2; }
    else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 3; }
    else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; n = 4; }
    else { *out = '?'; return 1; }
    for (int i = 1; i < n; i++) {
        unsigned char t = (unsigned char)s[i];
        if ((t & 0xC0) != 0x80) { *out = '?'; return 1; }
        cp = (cp << 6) | (t & 0x3F);
    }
    *out = cp; return n;
}
static int cp_is_modifier(uint32_t cp) {
    return cp == 0xFE0F || cp == 0x200D || (cp >= 0x1F3FB && cp <= 0x1F3FF);
}
static InaFont *font_for_cp(uint32_t cp, int bold) {
    ina_fonts_load();
    if (!ina_font_regular.ok) return NULL;
    int emojiish = cp >= 0x1F000 || (cp >= 0x2600 && cp <= 0x27BF) ||
                   cp == 0x2764 || cp == 0x2B50;
    if (ina_font_emoji.ok && (emojiish ||
        (stbtt_FindGlyphIndex(&ina_font_regular.info, (int)cp) == 0 &&
         stbtt_FindGlyphIndex(&ina_font_emoji.info, (int)cp) != 0)))
        return &ina_font_emoji;
    if (bold && ina_font_semibold.ok) return &ina_font_semibold;
    return &ina_font_regular;
}
/* scale unit -> font pixel height: scale 3 = 17pt body, 6 = 34pt title */
static double font_px_for_scale(int scale) { return scale * 5.67; }
static double ttf_text_width(const char *utf8, double px, int bold) {
    ina_fonts_load();
    if (!ina_font_regular.ok) return -1;
    double w = 0; uint32_t prev = 0; InaFont *prev_font = NULL;
    const char *p = utf8;
    while (*p) {
        uint32_t cp; int used = decode_cp(p, &cp); p += used;
        if (cp_is_modifier(cp)) continue;
        InaFont *font = font_for_cp(cp, bold);
        if (!font) continue;
        float sc = stbtt_ScaleForMappingEmToPixels(&font->info, (float)px);
        if (prev && prev_font == font)
            w += stbtt_GetCodepointKernAdvance(&font->info, (int)prev, (int)cp) * sc;
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&font->info, (int)cp, &adv, &lsb);
        w += adv * sc;
        prev = cp; prev_font = font;
    }
    return w;
}
static int clamp_scale(int s) { return s < 1 ? 1 : s > 16 ? 16 : s; }
static double advance(int scale) { return 5.4 * clamp_scale(scale); }
static double span_width(size_t glyphs, int scale) {
    return glyphs ? (double)glyphs * advance(scale) - 0.6 * clamp_scale(scale) : 0;
}

double ina_tl_text_line_width(const char *utf8, int scale) {
    if (!utf8) return 0;
    double w = ttf_text_width(utf8, font_px_for_scale(clamp_scale(scale)), 0);
    if (w >= 0) return w;
    return span_width(glyph_count(utf8, strlen(utf8)), scale);
}

/* ---------------- line breaking ---------------- */
typedef struct { char **v; size_t n, cap; } Lines;
static void lines_push(Lines *L, const char *s, size_t len) {
    if (L->n == L->cap) {
        L->cap = L->cap ? L->cap * 2 : 8;
        L->v = realloc(L->v, L->cap * sizeof(char *));
    }
    char *copy = malloc(len + 1);
    memcpy(copy, s, len); copy[len] = 0;
    L->v[L->n++] = copy;
}
static void lines_free(Lines *L) {
    for (size_t i = 0; i < L->n; i++) free(L->v[i]);
    free(L->v); memset(L, 0, sizeof(*L));
}

/* Append word to current line buffer (dynamic), hard-breaking if needed. */
typedef struct { char *v; size_t n, cap; } Buf;
static void buf_add(Buf *b, const char *s, size_t len) {
    if (b->n + len + 1 > b->cap) {
        b->cap = (b->n + len + 1) * 2;
        b->v = realloc(b->v, b->cap);
    }
    memcpy(b->v + b->n, s, len); b->n += len; b->v[b->n] = 0;
}
static void buf_clear(Buf *b) { b->n = 0; if (b->v) b->v[0] = 0; }

static double slice_width(const char *s, size_t len, int scale) {
    char *tmp = malloc(len + 1);
    memcpy(tmp, s, len); tmp[len] = 0;
    double w = ina_tl_text_line_width(tmp, scale);
    free(tmp);
    return w;
}
static void break_paragraph(Lines *L, const char *s, size_t len,
                            int scale, double max_w, int wrap) {
    if (!wrap || max_w <= 0) { lines_push(L, s, len); return; }
    Buf cur = {0};
    size_t i = 0; int any_word = 0;
    while (i < len) {
        while (i < len && (s[i] == ' ' || s[i] == '	')) i++;
        if (i >= len) break;
        size_t ws = i;
        while (i < len && s[i] != ' ' && s[i] != '	') i++;
        size_t wl = i - ws;
        any_word = 1;
        double word_w = slice_width(s + ws, wl, scale);
        if (cur.n && ina_tl_text_line_width(cur.v, scale) +
                         ina_tl_text_line_width(" ", scale) + word_w > max_w) {
            lines_push(L, cur.v, cur.n);
            buf_clear(&cur);
        }
        if (word_w > max_w) { /* hard-break by measured width */
            size_t off = ws;
            while (slice_width(s + off, (ws + wl) - off, scale) > max_w) {
                size_t bytes = 0; char ch;
                while (off + bytes < ws + wl) {
                    size_t step = (size_t)decode_glyph(s + off + bytes, &ch);
                    if (bytes && slice_width(s + off, bytes + step, scale) > max_w)
                        break;
                    bytes += step;
                }
                if (!bytes) bytes = (size_t)decode_glyph(s + off, &ch);
                lines_push(L, s + off, bytes);
                off += bytes;
            }
            buf_add(&cur, s + off, (ws + wl) - off);
        } else {
            if (cur.n) buf_add(&cur, " ", 1);
            buf_add(&cur, s + ws, wl);
        }
    }
    if (cur.n || !any_word) lines_push(L, cur.v ? cur.v : "", cur.n);
    free(cur.v);
}

static Lines break_text(const char *text, int scale, double max_w,
                        int wrap, int max_lines) {
    Lines L = {0};
    if (!text) text = "";
    const char *p = text;
    for (;;) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len && p[len - 1] == '\r') len--;
        break_paragraph(&L, p, len, scale, max_w, wrap);
        if (!nl) break;
        p = nl + 1;
    }
    if (max_lines > 0 && L.n > (size_t)max_lines) {
        for (size_t i = (size_t)max_lines; i < L.n; i++) free(L.v[i]);
        L.n = (size_t)max_lines;
        /* ellipsize last kept line to fit max_w when wrapping */
        char *last = L.v[L.n - 1];
        if (wrap && max_w > 0) {
            while (last[0] && ina_tl_text_line_width(last, scale) +
                   ina_tl_text_line_width("...", scale) + advance(scale) > max_w)
                last[strlen(last) - 1] = 0;
        }
        size_t need = strlen(last) + 4;
        char *grown = realloc(last, need);
        strcat(grown, "...");
        L.v[L.n - 1] = grown;
    }
    return L;
}

int ina_tl_text_line_count(const char *utf8, int scale, double max_w, int wrap) {
    Lines L = break_text(utf8, scale, max_w, wrap, 0);
    int n = (int)L.n;
    lines_free(&L);
    return n;
}

/* ---------------- constructors ---------------- */
static InaTLNode node_defaults(InaTLKind kind) {
    InaTLNode n; memset(&n, 0, sizeof(n));
    n.kind = kind; n.fixed_w = n.fixed_h = -1;
    n.align = INA_TL_STRETCH; n.text_align = INA_TL_START;
    n.scale = 2; n.wrap = 1;
    n.color = (InaTLColor){0, 0, 0, 255};
    return n;
}
InaTLNode ina_tl_text(const char *utf8, int scale, InaTLColor color) {
    InaTLNode n = node_defaults(INA_TL_TEXT);
    n.text = utf8; n.scale = clamp_scale(scale); n.color = color;
    return n;
}
InaTLNode ina_tl_vstack(InaTLNode **c, size_t count, double spacing) {
    InaTLNode n = node_defaults(INA_TL_VSTACK);
    n.children = c; n.child_count = count; n.spacing = spacing;
    return n;
}
InaTLNode ina_tl_hstack(InaTLNode **c, size_t count, double spacing) {
    InaTLNode n = node_defaults(INA_TL_HSTACK);
    n.children = c; n.child_count = count; n.spacing = spacing;
    return n;
}
InaTLNode ina_tl_box(double w, double h, InaTLColor background) {
    InaTLNode n = node_defaults(INA_TL_BOX);
    n.fixed_w = w; n.fixed_h = h; n.background = background;
    return n;
}

/* ---------------- measure / layout ---------------- */
static double clamp_size(double v, double fixed, double minv, double maxv) {
    if (fixed >= 0) v = fixed;
    if (v < minv) v = minv;
    if (maxv >= 0 && v > maxv && fixed < 0) v = maxv;
    return v;
}

InaTLSize ina_tl_measure(InaTLNode *node, double max_w, double max_h) {
    InaTLSize s = {0, 0};
    if (!node) return s;
    double pad_w = node->padding.left + node->padding.right;
    double pad_h = node->padding.top + node->padding.bottom;
    double inner_max_w = max_w >= 0 ? fmax(0, max_w - pad_w) : -1;
    double inner_max_h = max_h >= 0 ? fmax(0, max_h - pad_h) : -1;
    if (node->fixed_w >= 0) inner_max_w = fmax(0, node->fixed_w - pad_w);

    if (node->kind == INA_TL_TEXT) {
        Lines L = break_text(node->text, node->scale, inner_max_w,
                             node->wrap, node->max_lines);
        double w = 0;
        for (size_t i = 0; i < L.n; i++)
            w = fmax(w, ina_tl_text_line_width(L.v[i], node->scale));
        double lh = 7.0 * clamp_scale(node->scale);
        s.w = w + pad_w;
        s.h = (L.n ? (double)L.n * lh + (double)(L.n - 1) * node->line_spacing : 0) + pad_h;
        lines_free(&L);
    } else if (node->kind == INA_TL_BOX) {
        s.w = pad_w; s.h = pad_h;
    } else {
        int vert = node->kind == INA_TL_VSTACK;
        double main = 0, cross = 0;
        for (size_t i = 0; i < node->child_count; i++) {
            InaTLSize cs = vert ? ina_tl_measure(node->children[i], inner_max_w, -1)
                                : ina_tl_measure(node->children[i], -1, inner_max_h);
            main += vert ? cs.h : cs.w;
            cross = fmax(cross, vert ? cs.w : cs.h);
            if (i + 1 < node->child_count) main += node->spacing;
        }
        s.w = (vert ? cross : main) + pad_w;
        s.h = (vert ? main : cross) + pad_h;
    }
    s.w = clamp_size(s.w, node->fixed_w, node->min_w, max_w);
    s.h = clamp_size(s.h, node->fixed_h, node->min_h, max_h);
    return s;
}

void ina_tl_layout(InaTLNode *node, InaTLRect rect) {
    if (!node) return;
    node->frame = rect;
    if (node->kind != INA_TL_VSTACK && node->kind != INA_TL_HSTACK) return;
    int vert = node->kind == INA_TL_VSTACK;
    InaTLRect inner = { rect.x + node->padding.left, rect.y + node->padding.top,
                        fmax(0, rect.w - node->padding.left - node->padding.right),
                        fmax(0, rect.h - node->padding.top - node->padding.bottom) };
    size_t n = node->child_count;
    InaTLSize *sizes = calloc(n ? n : 1, sizeof(InaTLSize));
    double total = 0;
    for (size_t i = 0; i < n; i++) {
        sizes[i] = vert ? ina_tl_measure(node->children[i], inner.w, -1)
                        : ina_tl_measure(node->children[i], -1, inner.h);
        total += vert ? sizes[i].h : sizes[i].w;
        if (i + 1 < n) total += node->spacing;
    }
    double inner_main = vert ? inner.h : inner.w;
    double surplus = fmax(0, inner_main - total);
    double offset = 0, extra_gap = 0;
    if (node->justify == INA_TL_JUSTIFY_CENTER) offset = surplus / 2;
    else if (node->justify == INA_TL_JUSTIFY_END) offset = surplus;
    else if (node->justify == INA_TL_JUSTIFY_SPACE_BETWEEN && n > 1)
        extra_gap = surplus / (double)(n - 1);

    double cursor = (vert ? inner.y : inner.x) + offset;
    for (size_t i = 0; i < n; i++) {
        InaTLNode *child = node->children[i];
        double cw = sizes[i].w, ch = sizes[i].h;
        double inner_cross = vert ? inner.w : inner.h;
        double child_cross_fixed = vert ? child->fixed_w : child->fixed_h;
        if (node->align == INA_TL_STRETCH && child_cross_fixed < 0) {
            if (vert) cw = inner_cross; else ch = inner_cross;
        }
        double cross_pos = vert ? inner.x : inner.y;
        double cross_size = vert ? cw : ch;
        if (node->align == INA_TL_CENTER) cross_pos += (inner_cross - cross_size) / 2;
        else if (node->align == INA_TL_END) cross_pos += inner_cross - cross_size;
        InaTLRect r = vert ? (InaTLRect){cross_pos, cursor, cw, ch}
                           : (InaTLRect){cursor, cross_pos, cw, ch};
        ina_tl_layout(child, r);
        cursor += (vert ? ch : cw) + node->spacing + extra_gap;
    }
    free(sizes);
}

/* ---------------- framebuffer / render ---------------- */
int ina_tl_fb_create(InaTLFramebuffer *fb, int width, int height, InaTLColor clear) {
    if (!fb || width <= 0 || height <= 0) return 0;
    fb->pixels = malloc((size_t)width * (size_t)height * 4);
    if (!fb->pixels) return 0;
    fb->width = width; fb->height = height; fb->owns_pixels = 1;
    ina_tl_fb_fill(fb, clear);
    return 1;
}
void ina_tl_fb_free(InaTLFramebuffer *fb) {
    if (!fb) return;
    if (fb->owns_pixels) free(fb->pixels);
    fb->pixels = NULL; fb->width = fb->height = fb->owns_pixels = 0;
}
void ina_tl_fb_fill(InaTLFramebuffer *fb, InaTLColor c) {
    if (!fb || !fb->pixels) return;
    for (long i = 0; i < (long)fb->width * fb->height; i++) {
        fb->pixels[i * 4 + 0] = c.r; fb->pixels[i * 4 + 1] = c.g;
        fb->pixels[i * 4 + 2] = c.b; fb->pixels[i * 4 + 3] = c.a;
    }
}
static void blend_px(InaTLFramebuffer *fb, int x, int y, InaTLColor c,
                     InaTLRect clip) {
    if (x < 0 || y < 0 || x >= fb->width || y >= fb->height) return;
    if (x < clip.x || y < clip.y || x >= clip.x + clip.w || y >= clip.y + clip.h) return;
    uint8_t *p = fb->pixels + ((size_t)y * fb->width + x) * 4;
    double a = c.a / 255.0;
    p[0] = (uint8_t)lround(c.r * a + p[0] * (1 - a));
    p[1] = (uint8_t)lround(c.g * a + p[1] * (1 - a));
    p[2] = (uint8_t)lround(c.b * a + p[2] * (1 - a));
    p[3] = 255;
}

static void blend_px_alpha(InaTLFramebuffer *fb, int x, int y,
                           InaTLColor c, double coverage, InaTLRect clip) {
    if (coverage <= 0) return;
    if (coverage > 1) coverage = 1;
    InaTLColor cc = c;
    cc.a = (uint8_t)lround(c.a * coverage);
    if (cc.a) blend_px(fb, x, y, cc, clip);
}

/* Draw UTF-8 with Inter/Noto Emoji at px height, top-left (x,y),
 * optional horizontal squash (1 = natural). Returns drawn width,
 * or -1 when fonts are unavailable (caller falls back to strokes). */
static double draw_text_ttf(InaTLFramebuffer *fb, const char *utf8,
                            double x, double y, double px, int bold,
                            InaTLColor c, InaTLRect clip, double squash) {
    ina_fonts_load();
    if (!ina_font_regular.ok) return -1;
    double baseline = y + px * 0.92;
    double cx = x; uint32_t prev = 0; InaFont *prev_font = NULL;
    const char *p = utf8;
    while (*p) {
        uint32_t cp; int used = decode_cp(p, &cp); p += used;
        if (cp_is_modifier(cp)) continue;
        InaFont *font = font_for_cp(cp, bold);
        if (!font) continue;
        float sc = stbtt_ScaleForMappingEmToPixels(&font->info, (float)px);
        if (prev && prev_font == font)
            cx += stbtt_GetCodepointKernAdvance(&font->info, (int)prev, (int)cp) * sc * squash;
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&font->info, (int)cp, &adv, &lsb);
        if (cp != ' ') {
            int gw = 0, gh = 0, xoff = 0, yoff = 0;
            unsigned char *bmp = stbtt_GetCodepointBitmap(
                &font->info, (float)(sc * squash), sc, (int)cp,
                &gw, &gh, &xoff, &yoff);
            if (bmp) {
                int gx = (int)lround(cx) + xoff;
                int gy = (int)lround(baseline) + yoff;
                for (int yy = 0; yy < gh; yy++)
                    for (int xx = 0; xx < gw; xx++) {
                        unsigned char cov = bmp[yy * gw + xx];
                        if (cov) blend_px_alpha(fb, gx + xx, gy + yy, c,
                                                cov / 255.0, clip);
                    }
                stbtt_FreeBitmap(bmp, NULL);
            }
        }
        cx += adv * sc * squash;
        prev = cp; prev_font = font;
    }
    return cx - x;
}
double ina_tl_draw_text_px(InaTLFramebuffer *fb, const char *utf8,
                           double x, double y, double px, int bold,
                           InaTLColor color) {
    if (!fb || !fb->pixels || !utf8) return 0;
    InaTLRect clip = {0, 0, fb->width, fb->height};
    double w = draw_text_ttf(fb, utf8, x, y, px, bold, color, clip, 1.0);
    if (w >= 0) return w;
    /* stroke fallback at nearest scale */
    int scale = clamp_scale((int)lround(px / 5.67));
    InaTLNode node = ina_tl_text(utf8, scale, color);
    node.bold = bold; node.wrap = 0;
    ina_tl_layout(&node, (InaTLRect){x, y, 100000, 7.0 * scale});
    ina_tl_render(&node, fb);
    return ina_tl_text_line_width(utf8, scale);
}
double ina_tl_text_width_px(const char *utf8, double px, int bold) {
    if (!utf8) return 0;
    double w = ttf_text_width(utf8, px, bold);
    if (w >= 0) return w;
    return ina_tl_text_line_width(utf8, clamp_scale((int)lround(px / 5.67)));
}
/* One anti-aliased round-cap segment (distance coverage). */
static void stroke_segment(InaTLFramebuffer *fb, double x0, double y0,
                           double x1, double y1, double radius,
                           InaTLColor c, InaTLRect clip) {
    double minx = fmin(x0, x1) - radius - 1, maxx = fmax(x0, x1) + radius + 1;
    double miny = fmin(y0, y1) - radius - 1, maxy = fmax(y0, y1) + radius + 1;
    double dx = x1 - x0, dy = y1 - y0;
    double len2 = dx * dx + dy * dy;
    for (int y = (int)floor(miny); y <= (int)ceil(maxy); y++)
        for (int x = (int)floor(minx); x <= (int)ceil(maxx); x++) {
            double px = x + 0.5, py = y + 0.5;
            double t = len2 > 0 ? ((px - x0) * dx + (py - y0) * dy) / len2 : 0;
            t = fmin(1, fmax(0, t));
            double ex = px - (x0 + t * dx), ey = py - (y0 + t * dy);
            double d = sqrt(ex * ex + ey * ey);
            double cov = radius + 0.5 - d;
            if (cov > 0) blend_px_alpha(fb, x, y, c, cov, clip);
        }
}
/* Draw one stroke glyph with its 4x6 grid mapped to unit_x/unit_y px.
   Polylines are Chaikin corner-cut twice so curves (o/a/s/e...) are
   smooth, not angular, at any size. */
static void draw_glyph_stroke(InaTLFramebuffer *fb, char g, double ox,
                              double oy, double unit_x, double unit_y,
                              int bold, InaTLColor c, InaTLRect clip) {
    const char *spec = stroke_for(g);
    double radius = fmin(unit_x, unit_y) * (bold ? 0.55 : 0.42);
    if (radius < 0.45) radius = 0.45;
    double pts[64][2];
    int n = 0;
    for (const char *p = spec;; p++) {
        if (*p == '|' || *p == 0) {
            if (n == 1) {
                stroke_segment(fb, pts[0][0], pts[0][1], pts[0][0],
                               pts[0][1], radius, c, clip);
            } else if (n > 1) {
                double cur[64][2], nxt[128][2];
                int cn = n;
                for (int i = 0; i < n; i++) {
                    cur[i][0] = pts[i][0]; cur[i][1] = pts[i][1];
                }
                for (int iter = 0; iter < 2 && cn < 60; iter++) {
                    int nn = 0;
                    nxt[nn][0] = cur[0][0]; nxt[nn][1] = cur[0][1]; nn++;
                    for (int i = 0; i + 1 < cn; i++) {
                        nxt[nn][0] = cur[i][0] * 0.75 + cur[i + 1][0] * 0.25;
                        nxt[nn][1] = cur[i][1] * 0.75 + cur[i + 1][1] * 0.25;
                        nn++;
                        nxt[nn][0] = cur[i][0] * 0.25 + cur[i + 1][0] * 0.75;
                        nxt[nn][1] = cur[i][1] * 0.25 + cur[i + 1][1] * 0.75;
                        nn++;
                    }
                    nxt[nn][0] = cur[cn - 1][0];
                    nxt[nn][1] = cur[cn - 1][1]; nn++;
                    cn = nn;
                    for (int i = 0; i < cn && i < 64; i++) {
                        cur[i][0] = nxt[i][0]; cur[i][1] = nxt[i][1];
                    }
                    if (cn > 64) cn = 64;
                }
                for (int i = 0; i + 1 < cn; i++)
                    stroke_segment(fb, cur[i][0], cur[i][1], cur[i + 1][0],
                                   cur[i + 1][1], radius, c, clip);
            }
            n = 0;
            if (*p == 0) break;
            continue;
        }
        if (*p < '0' || *p > '9') continue;
        if (n < 64) {
            pts[n][0] = ox + (*p - '0') * unit_x;
            pts[n][1] = oy + (p[1] - '0') * unit_y;
            n++;
        }
        p++;
    }
}
static InaTLRect rect_intersect(InaTLRect a, InaTLRect b) {
    double x = fmax(a.x, b.x), y = fmax(a.y, b.y);
    double r = fmin(a.x + a.w, b.x + b.w), bot = fmin(a.y + a.h, b.y + b.h);
    return (InaTLRect){x, y, fmax(0, r - x), fmax(0, bot - y)};
}
static void fill_rect(InaTLFramebuffer *fb, InaTLRect r, double radius,
                      InaTLColor c, InaTLRect clip) {
    if (c.a == 0) return;
    double maxr = fmin(r.w, r.h) / 2;
    if (radius > maxr) radius = maxr;
    if (radius < 0) radius = 0;
    int x0 = (int)floor(r.x), y0 = (int)floor(r.y);
    int x1 = (int)ceil(r.x + r.w), y1 = (int)ceil(r.y + r.h);
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
        double cx = x + 0.5, cy = y + 0.5;
        if (cx < r.x || cy < r.y || cx >= r.x + r.w || cy >= r.y + r.h) continue;
        if (radius > 0) {
            double qx = fmin(fmax(cx, r.x + radius), r.x + r.w - radius);
            double qy = fmin(fmax(cy, r.y + radius), r.y + r.h - radius);
            double dx = cx - qx, dy = cy - qy;
            if (dx * dx + dy * dy > radius * radius) continue;
        }
        blend_px(fb, x, y, c, clip);
    }
}
static void draw_text(InaTLNode *node, InaTLFramebuffer *fb, InaTLRect clip) {
    InaTLRect inner = { node->frame.x + node->padding.left,
                        node->frame.y + node->padding.top,
                        fmax(0, node->frame.w - node->padding.left - node->padding.right),
                        fmax(0, node->frame.h - node->padding.top - node->padding.bottom) };
    Lines L = break_text(node->text, node->scale, inner.w, node->wrap, node->max_lines);
    int scale = clamp_scale(node->scale);
    double lh = 7.0 * scale + node->line_spacing;
    for (size_t li = 0; li < L.n; li++) {
        double lw = ina_tl_text_line_width(L.v[li], scale);
        double x = inner.x;
        if (node->text_align == INA_TL_CENTER) x += (inner.w - lw) / 2;
        else if (node->text_align == INA_TL_END) x += inner.w - lw;
        double y = inner.y + (double)li * lh;
        if (draw_text_ttf(fb, L.v[li], x, y, font_px_for_scale(scale),
                          node->bold, node->color, clip, 1.0) >= 0)
            continue;
        double cx = x;
        const char *p = L.v[li];
        while (*p) {
            char g; int used = decode_glyph(p, &g); p += used;
            /* 4-wide grid stretched to ~4.6 cells: proportional feel,
               same advance/metrics as before. */
            draw_glyph_stroke(fb, g, cx + scale * 0.2, y + scale * 0.5,
                              scale * 1.15, (double)scale, node->bold,
                              node->color, clip);
            cx += advance(scale);
        }
    }
    lines_free(&L);
}
static void render_rec(InaTLNode *node, InaTLFramebuffer *fb, InaTLRect clip) {
    if (!node) return;
    InaTLRect own = rect_intersect(clip, node->frame);
    fill_rect(fb, node->frame, node->corner_radius, node->background, clip);
    if (node->kind == INA_TL_TEXT) draw_text(node, fb, own);
    for (size_t i = 0; i < node->child_count; i++)
        render_rec(node->children[i], fb, own);
}
void ina_tl_render(InaTLNode *node, InaTLFramebuffer *fb) {
    if (!node || !fb || !fb->pixels) return;
    render_rec(node, fb, (InaTLRect){0, 0, fb->width, fb->height});
}

/* ---------------- fit rendering (fixed slots) ---------------- */
double ina_tl_text_fit_width(const char *utf8, double max_w, int scale) {
    double natural = ina_tl_text_line_width(utf8, scale);
    if (max_w > 0 && natural > max_w) return max_w;
    return natural;
}
double ina_tl_render_text_fit(InaTLFramebuffer *fb, const char *utf8,
                              double cx, double y, double max_w, int scale,
                              InaTLColor color, int bold) {
    if (!fb || !fb->pixels || !utf8 || !*utf8) return 0;
    scale = clamp_scale(scale);
    {
        double px = font_px_for_scale(scale);
        double natural_w = ttf_text_width(utf8, px, bold);
        if (natural_w >= 0) {
            double squash = (max_w > 0 && natural_w > max_w)
                                ? max_w / natural_w : 1.0;
            double drawn_w = natural_w * squash;
            InaTLRect clip = {0, 0, fb->width, fb->height};
            draw_text_ttf(fb, utf8, cx - drawn_w / 2.0, y, px, bold,
                          color, clip, squash);
            return drawn_w;
        }
    }
    size_t glyphs = glyph_count(utf8, strlen(utf8));
    if (!glyphs) return 0;
    double natural = span_width(glyphs, scale);
    double adv = advance(scale);
    if (max_w > 0 && natural > max_w)
        adv = (max_w + (double)scale * (max_w / natural)) / (double)glyphs;
    /* drawn ink width: last glyph has no trailing tracking */
    double unit = adv / 5.4;
    double drawn = adv * (double)(glyphs - 1) + unit * 5.0;
    if (max_w > 0 && drawn > max_w) { /* rescale exactly into the slot */
        double k = max_w / drawn;
        adv *= k; unit *= k; drawn = max_w;
    }
    double x0 = cx - drawn / 2.0;
    InaTLRect clip = {0, 0, fb->width, fb->height};
    const char *p = utf8;
    size_t gi = 0;
    while (*p) {
        char g; int used = decode_glyph(p, &g); p += used;
        double gx = x0 + (double)gi * adv;
        draw_glyph_stroke(fb, g, gx + unit * 0.2, y + scale * 0.5,
                          unit * 1.15, (double)scale, bold, color, clip);
        gi++;
    }
    return drawn;
}

/* ---------------- PNG (stored deflate blocks) ---------------- */
static uint32_t png_crc(const unsigned char *buf, size_t len) {
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < len; i++) {
        c ^= buf[i];
        for (int k = 0; k < 8; k++) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
    }
    return c ^ 0xffffffffu;
}
static void put_u32(FILE *f, uint32_t v) {
    unsigned char b[4] = {(unsigned char)(v >> 24), (unsigned char)(v >> 16),
                          (unsigned char)(v >> 8), (unsigned char)v};
    fwrite(b, 1, 4, f);
}
static void write_chunk(FILE *f, const char *type, const unsigned char *data, size_t len) {
    put_u32(f, (uint32_t)len);
    fwrite(type, 1, 4, f);
    if (len) fwrite(data, 1, len, f);
    unsigned char *tmp = malloc(4 + len);
    memcpy(tmp, type, 4);
    if (len) memcpy(tmp + 4, data, len);
    put_u32(f, png_crc(tmp, 4 + len));
    free(tmp);
}
int ina_tl_fb_write_png(const InaTLFramebuffer *fb, const char *path) {
    if (!fb || !fb->pixels || !path) return 0;
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    static const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    fwrite(sig, 1, 8, f);
    unsigned char ihdr[13] = {0};
    ihdr[0] = (unsigned char)(fb->width >> 24); ihdr[1] = (unsigned char)(fb->width >> 16);
    ihdr[2] = (unsigned char)(fb->width >> 8);  ihdr[3] = (unsigned char)fb->width;
    ihdr[4] = (unsigned char)(fb->height >> 24); ihdr[5] = (unsigned char)(fb->height >> 16);
    ihdr[6] = (unsigned char)(fb->height >> 8);  ihdr[7] = (unsigned char)fb->height;
    ihdr[8] = 8; ihdr[9] = 6;
    write_chunk(f, "IHDR", ihdr, 13);
    size_t stride = 1 + (size_t)fb->width * 4;
    size_t raw_len = stride * (size_t)fb->height;
    unsigned char *raw = malloc(raw_len);
    for (int y = 0; y < fb->height; y++) {
        raw[y * stride] = 0;
        memcpy(raw + y * stride + 1, fb->pixels + (size_t)y * fb->width * 4,
               (size_t)fb->width * 4);
    }
    size_t blocks = (raw_len + 65534) / 65535;
    unsigned char *z = malloc(2 + raw_len + blocks * 5 + 4);
    size_t zp = 0, off = 0;
    z[zp++] = 0x78; z[zp++] = 0x01;
    while (off < raw_len) {
        size_t n = raw_len - off > 65535 ? 65535 : raw_len - off;
        z[zp++] = (unsigned char)(off + n >= raw_len ? 1 : 0);
        z[zp++] = (unsigned char)(n & 0xff); z[zp++] = (unsigned char)((n >> 8) & 0xff);
        z[zp++] = (unsigned char)(~n & 0xff); z[zp++] = (unsigned char)((~n >> 8) & 0xff);
        memcpy(z + zp, raw + off, n); zp += n; off += n;
    }
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw_len; i++) { a = (a + raw[i]) % 65521; b = (b + a) % 65521; }
    uint32_t adler = (b << 16) | a;
    z[zp++] = (unsigned char)(adler >> 24); z[zp++] = (unsigned char)(adler >> 16);
    z[zp++] = (unsigned char)(adler >> 8);  z[zp++] = (unsigned char)adler;
    write_chunk(f, "IDAT", z, zp);
    write_chunk(f, "IEND", NULL, 0);
    free(raw); free(z);
    return fclose(f) == 0;
}

/* ---------------- verification helpers ---------------- */
uint64_t ina_tl_fb_checksum(const InaTLFramebuffer *fb) {
    uint64_t h = 1469598103934665603ULL;
    if (!fb || !fb->pixels) return h;
    size_t len = (size_t)fb->width * (size_t)fb->height * 4;
    for (size_t i = 0; i < len; i++) { h ^= fb->pixels[i]; h *= 1099511628211ULL; }
    return h;
}
long ina_tl_fb_count_color(const InaTLFramebuffer *fb, InaTLColor c) {
    long n = 0;
    if (!fb || !fb->pixels) return 0;
    for (long i = 0; i < (long)fb->width * fb->height; i++) {
        const uint8_t *p = fb->pixels + i * 4;
        if (p[0] == c.r && p[1] == c.g && p[2] == c.b && p[3] == c.a) n++;
    }
    return n;
}
long ina_tl_fb_diff_count(const InaTLFramebuffer *a, const InaTLFramebuffer *b) {
    if (!a || !b || a->width != b->width || a->height != b->height) return -1;
    long n = 0;
    for (long i = 0; i < (long)a->width * a->height; i++)
        if (memcmp(a->pixels + i * 4, b->pixels + i * 4, 4) != 0) n++;
    return n;
}
int ina_tl_fb_diff_bbox(const InaTLFramebuffer *a, const InaTLFramebuffer *b,
                        InaTLRect *out) {
    if (!a || !b || a->width != b->width || a->height != b->height || !out) return 0;
    int x0 = a->width, y0 = a->height, x1 = -1, y1 = -1;
    for (int y = 0; y < a->height; y++) for (int x = 0; x < a->width; x++) {
        size_t i = ((size_t)y * a->width + x) * 4;
        if (memcmp(a->pixels + i, b->pixels + i, 4) != 0) {
            if (x < x0) x0 = x;
            if (y < y0) y0 = y;
            if (x > x1) x1 = x;
            if (y > y1) y1 = y;
        }
    }
    if (x1 < 0) return 0;
    *out = (InaTLRect){x0, y0, x1 - x0 + 1, y1 - y0 + 1};
    return 1;
}
