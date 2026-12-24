/* ina_text_layout — clean-room text/layout renderer for a view tree.
 *
 * No Apple code, no Apple fonts, no downloaded assets. Glyphs are a
 * hand-drawn vector stroke font (anti-aliased) in ina_text_layout.c.
 *
 * Integration contract (deliberately tiny, no Scene/SwiftUI/input):
 *   1. Build a tree of InaTLNode (borrowed children/text; caller owns all).
 *   2. InaTLSize s = ina_tl_measure(root, max_w, max_h);   // -1 = unbounded
 *   3. ina_tl_layout(root, (InaTLRect){x, y, w, h});       // fills ->frame
 *   4. ina_tl_render(root, &fb);                           // RGBA8 pixels
 * An existing framebuffer (e.g. InaCGContext.pixels/width/height) can be
 * wrapped without copying: InaTLFramebuffer fb = {ctx->pixels, ctx->width,
 * ctx->height, 0};  (owns_pixels = 0, do not ina_tl_fb_free the pixels).
 */
#ifndef INA_TEXT_LAYOUT_H
#define INA_TEXT_LAYOUT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { double x, y, w, h; } InaTLRect;
typedef struct { double w, h; } InaTLSize;
typedef struct { double top, left, bottom, right; } InaTLInsets;
typedef struct { uint8_t r, g, b, a; } InaTLColor;

typedef enum { INA_TL_TEXT = 0, INA_TL_VSTACK, INA_TL_HSTACK, INA_TL_BOX } InaTLKind;
/* Cross-axis placement inside a stack; also text line alignment
 * (STRETCH behaves as START for text lines). */
typedef enum { INA_TL_START = 0, INA_TL_CENTER, INA_TL_END, INA_TL_STRETCH } InaTLAlign;
/* Main-axis distribution when a stack frame is larger than its content. */
typedef enum { INA_TL_JUSTIFY_START = 0, INA_TL_JUSTIFY_CENTER,
               INA_TL_JUSTIFY_END, INA_TL_JUSTIFY_SPACE_BETWEEN } InaTLJustify;

typedef struct InaTLNode {
    InaTLKind kind;
    /* output of ina_tl_layout */
    InaTLRect frame;
    /* sizing: -1 = automatic (measured from content) */
    double fixed_w, fixed_h;
    double min_w, min_h;              /* 0 = none */
    InaTLInsets padding;
    InaTLColor background;            /* a==0 = transparent */
    double corner_radius;             /* BOX / any node background */
    /* stack */
    struct InaTLNode **children;
    size_t child_count;
    double spacing;                   /* gap between children, main axis */
    InaTLAlign align;                 /* cross axis */
    InaTLJustify justify;             /* main axis surplus */
    /* text */
    const char *text;                 /* UTF-8, borrowed */
    int scale;                        /* glyph cell = scale px; cap height 7*scale */
    double line_spacing;              /* extra px between lines */
    InaTLAlign text_align;
    int wrap;                         /* 1 = word wrap (+ hard-break long words) */
    int max_lines;                    /* 0 = unlimited; overflow gets "..." */
    InaTLColor color;
    int bold;                         /* thicker stroke */
} InaTLNode;

/* Convenience constructors: return a node by value with sane defaults.
 * Children/text remain borrowed; keep them alive while measuring/rendering. */
InaTLNode ina_tl_text(const char *utf8, int scale, InaTLColor color);
InaTLNode ina_tl_vstack(InaTLNode **children, size_t count, double spacing);
InaTLNode ina_tl_hstack(InaTLNode **children, size_t count, double spacing);
InaTLNode ina_tl_box(double w, double h, InaTLColor background);

/* Text metrics: advance of one glyph cell is 6*scale px (5 px glyph + 1 px
 * tracking), line height is 7*scale + line_spacing. */
typedef struct InaTLFramebuffer InaTLFramebuffer;
double ina_tl_text_line_width(const char *utf8, int scale); /* single line, no wrap */
/* Direct px-height text (Inter/Noto Emoji): draw at top-left, measure. */
double ina_tl_draw_text_px(InaTLFramebuffer *fb, const char *utf8,
                           double x, double y, double px, int bold,
                           InaTLColor color);
double ina_tl_text_width_px(const char *utf8, double px, int bold);
int ina_tl_text_line_count(const char *utf8, int scale, double max_w, int wrap);

/* One-line fit rendering for fixed slots (tab labels, buttons): the
 * line is centred at cx with its top at y, keeping the full glyph
 * height (7*scale) and squashing horizontally only when the natural
 * width exceeds max_w, so a long label like "Certificates" stays
 * readable inside a 110pt tab slot instead of overflowing into its
 * neighbours. max_w <= 0 means no squash. Returns the drawn width. */
double ina_tl_text_fit_width(const char *utf8, double max_w, int scale);
double ina_tl_render_text_fit(InaTLFramebuffer *fb, const char *utf8,
                              double cx, double y, double max_w, int scale,
                              InaTLColor color, int bold);

InaTLSize ina_tl_measure(InaTLNode *node, double max_w, double max_h);
void ina_tl_layout(InaTLNode *node, InaTLRect rect);

/* Framebuffer: RGBA8, row-major, no row padding. (Named struct so the
 * fit-render prototype above can refer to it.) */
struct InaTLFramebuffer {
    uint8_t *pixels;
    int width, height;
    int owns_pixels;
};

int ina_tl_fb_create(InaTLFramebuffer *fb, int width, int height, InaTLColor clear);
void ina_tl_fb_free(InaTLFramebuffer *fb);
void ina_tl_fb_fill(InaTLFramebuffer *fb, InaTLColor c);
void ina_tl_render(InaTLNode *node, InaTLFramebuffer *fb);
int ina_tl_fb_write_png(const InaTLFramebuffer *fb, const char *path);

/* Verification helpers (pixel-diff / checksum tests). */
uint64_t ina_tl_fb_checksum(const InaTLFramebuffer *fb);          /* FNV-1a 64 */
long ina_tl_fb_count_color(const InaTLFramebuffer *fb, InaTLColor c);
long ina_tl_fb_diff_count(const InaTLFramebuffer *a, const InaTLFramebuffer *b);
int ina_tl_fb_diff_bbox(const InaTLFramebuffer *a, const InaTLFramebuffer *b,
                        InaTLRect *out); /* 0 if identical */

#ifdef __cplusplus
}
#endif
#endif
