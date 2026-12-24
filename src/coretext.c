/* Clean-room CoreText basics: CTFont, CTLine measure and draw over
   our bitmap font. Real shaping/bidi/font files are later work.
   No Apple code. */
#include "ina_ui.h"
#include <stdlib.h>
#include <string.h>

extern const char *ina_cf_string_utf8(void *o);

typedef struct { double size; int bold; char name[64]; long refcount; } InaCTFont;
typedef struct { char *text; double size; int bold; long refcount; } InaCTLine;

static InaCTFont *ct_font_create_with_name(void *name, double size, const void *matrix) {
    (void)matrix;
    InaCTFont *f = calloc(1, sizeof(*f));
    f->size = size > 0 ? size : 17;
    f->refcount = 1;
    const char *n = ina_cf_string_utf8(name);
    strncpy(f->name, n ? n : "System", sizeof(f->name) - 1);
    if (strstr(f->name, "Bold") || strstr(f->name, "bold")) f->bold = 1;
    return f;
}
static double ct_font_get_size(InaCTFont *f) { return f ? f->size : 17; }
static double ct_font_get_ascent(InaCTFont *f) { return (f ? f->size : 17) * 0.8; }
static double ct_font_get_descent(InaCTFont *f) { return (f ? f->size : 17) * 0.2; }
static double ct_font_get_leading(InaCTFont *f) { return (f ? f->size : 17) * 0.1; }

static InaCTLine *ct_line_create_with_attributed_string(void *attr) {
    InaCTLine *l = calloc(1, sizeof(*l));
    const char *s = ina_cf_string_utf8(attr);
    l->text = strdup(s ? s : "");
    l->size = 17;
    l->refcount = 1;
    return l;
}
static double ct_line_get_typographic_bounds(InaCTLine *l, double *ascent,
                                             double *descent, double *leading) {
    if (ascent) *ascent = l->size * 0.8;
    if (descent) *descent = l->size * 0.2;
    if (leading) *leading = l->size * 0.1;
    return ina_text_width(l->text, l->size);
}
static long ct_line_get_string_range_length(InaCTLine *l) {
    return l ? (long)strlen(l->text) : 0;
}
static void ct_line_draw(InaCTLine *l, InaCGContext *ctx) {
    if (!l || !ctx) return;
    /* CTLineDraw draws at the context text position; our subset uses
       the translation fields as that position. */
    ina_fb_draw_text(ctx, l->text, ctx->tx, ctx->ty, l->size, ctx->fill, l->bold);
}
struct InaSym { const char *name; void *addr; };
const struct InaSym ina_coretext_symbols[] = {
    {"_CTFontCreateWithName", (void *)ct_font_create_with_name},
    {"_CTFontGetSize", (void *)ct_font_get_size},
    {"_CTFontGetAscent", (void *)ct_font_get_ascent},
    {"_CTFontGetDescent", (void *)ct_font_get_descent},
    {"_CTFontGetLeading", (void *)ct_font_get_leading},
    {"_CTLineCreateWithAttributedString", (void *)ct_line_create_with_attributed_string},
    {"_CTLineGetTypographicBounds", (void *)ct_line_get_typographic_bounds},
    {"_CTLineGetStringRange", (void *)ct_line_get_string_range_length},
    {"_CTLineDraw", (void *)ct_line_draw},
    {NULL, NULL},
};
const int ina_coretext_symbol_count =
    (int)(sizeof(ina_coretext_symbols) / sizeof(ina_coretext_symbols[0])) - 1;
