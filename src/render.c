/* Clean-room framebuffer renderer: solid/rounded rects, Inter +
   Noto Emoji text via ina_text_layout, stored-block PNG writer,
   plus CGColor/CGContext basics. No Apple code/fonts. */
#define _GNU_SOURCE
#include "ina_ui.h"
#include "ina_text_layout.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

InaCGContext *ina_fb_create(int w, int h) {
    InaCGContext *ctx = calloc(1, sizeof(*ctx));
    ctx->width = w; ctx->height = h;
    ctx->pixels = calloc((size_t)w * h, 4);
    ctx->fill = (InaRGBA){0, 0, 0, 1};
    return ctx;
}
void ina_fb_free(InaCGContext *ctx) {
    if (!ctx) return;
    free(ctx->pixels);
    free(ctx);
}
static void blend(InaCGContext *ctx, int x, int y, InaRGBA c) {
    if (x < 0 || y < 0 || x >= ctx->width || y >= ctx->height) return;
    unsigned char *p = ctx->pixels + ((size_t)y * ctx->width + x) * 4;
    double a = c.a < 0 ? 0 : c.a > 1 ? 1 : c.a;
    p[0] = (unsigned char)(c.r * 255 * a + p[0] * (1 - a));
    p[1] = (unsigned char)(c.g * 255 * a + p[1] * (1 - a));
    p[2] = (unsigned char)(c.b * 255 * a + p[2] * (1 - a));
    p[3] = 255;
}
void ina_fb_fill_rect(InaCGContext *ctx, InaRect r, InaRGBA c) {
    int x0 = (int)lround(r.origin.x), y0 = (int)lround(r.origin.y);
    int x1 = (int)lround(r.origin.x + r.size.width);
    int y1 = (int)lround(r.origin.y + r.size.height);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) blend(ctx, x, y, c);
}
void ina_fb_fill_rounded(InaCGContext *ctx, InaRect r, double radius, InaRGBA c) {
    if (radius <= 0) { ina_fb_fill_rect(ctx, r, c); return; }
    double maxr = (r.size.width < r.size.height ? r.size.width : r.size.height) / 2;
    if (radius > maxr) radius = maxr;
    int x0 = (int)lround(r.origin.x), y0 = (int)lround(r.origin.y);
    int x1 = (int)lround(r.origin.x + r.size.width);
    int y1 = (int)lround(r.origin.y + r.size.height);
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            double cx = x + 0.5, cy = y + 0.5;
            double qx = cx < r.origin.x + radius ? r.origin.x + radius
                      : cx > r.origin.x + r.size.width - radius
                          ? r.origin.x + r.size.width - radius : cx;
            double qy = cy < r.origin.y + radius ? r.origin.y + radius
                      : cy > r.origin.y + r.size.height - radius
                          ? r.origin.y + r.size.height - radius : cy;
            double dx = cx - qx, dy = cy - qy;
            if (dx * dx + dy * dy <= radius * radius) blend(ctx, x, y, c);
        }
    }
}

double ina_text_width(const char *utf8, double font_size) {
    if (!utf8 || !*utf8) return 0;
    return ina_tl_text_width_px(utf8, font_size, 0);
}
void ina_fb_draw_text(InaCGContext *ctx, const char *utf8, double x, double y,
                      double font_size, InaRGBA c, int bold) {
    if (!ctx || !utf8) return;
    InaTLFramebuffer fb = {ctx->pixels, ctx->width, ctx->height, 0};
    InaTLColor col = {(uint8_t)lround(c.r * 255), (uint8_t)lround(c.g * 255),
                      (uint8_t)lround(c.b * 255), (uint8_t)lround(c.a * 255)};
    ina_tl_draw_text_px(&fb, utf8, x, y, font_size, bold, col);
}

/* ---- PNG writer: zlib stored blocks ---- */
static uint32_t crc_table[256];
static int crc_ready;
static uint32_t png_crc(const unsigned char *buf, size_t len) {
    if (!crc_ready) {
        for (uint32_t n = 0; n < 256; n++) {
            uint32_t c = n;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
            crc_table[n] = c;
        }
        crc_ready = 1;
    }
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < len; i++) c = crc_table[(c ^ buf[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}
static void put_u32(FILE *f, uint32_t v) {
    unsigned char b[4] = { v >> 24, v >> 16, v >> 8, v };
    fwrite(b, 1, 4, f);
}
static void write_chunk(FILE *f, const char *type, const unsigned char *data, size_t len) {
    put_u32(f, (uint32_t)len);
    fwrite(type, 1, 4, f);
    if (len) fwrite(data, 1, len, f);
    /* crc over type+data */
    unsigned char *tmp = malloc(4 + len);
    memcpy(tmp, type, 4);
    if (len) memcpy(tmp + 4, data, len);
    put_u32(f, png_crc(tmp, 4 + len));
    free(tmp);
}
int ina_fb_write_png(InaCGContext *ctx, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    static const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    fwrite(sig, 1, 8, f);
    unsigned char ihdr[13];
    ihdr[0] = ctx->width >> 24; ihdr[1] = ctx->width >> 16;
    ihdr[2] = ctx->width >> 8; ihdr[3] = ctx->width;
    ihdr[4] = ctx->height >> 24; ihdr[5] = ctx->height >> 16;
    ihdr[6] = ctx->height >> 8; ihdr[7] = ctx->height;
    ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = ihdr[11] = ihdr[12] = 0;
    write_chunk(f, "IHDR", ihdr, 13);
    size_t raw_len = (size_t)ctx->height * (1 + (size_t)ctx->width * 4);
    unsigned char *raw = malloc(raw_len);
    for (int y = 0; y < ctx->height; y++) {
        raw[y * (1 + (size_t)ctx->width * 4)] = 0;
        memcpy(raw + y * (1 + (size_t)ctx->width * 4) + 1,
               ctx->pixels + (size_t)y * ctx->width * 4,
               (size_t)ctx->width * 4);
    }
    size_t blocks = (raw_len + 65534) / 65535;
    size_t z_len = 2 + raw_len + blocks * 5 + 4;
    unsigned char *z = malloc(z_len);
    size_t zp = 0;
    z[zp++] = 0x78; z[zp++] = 0x01;
    size_t off = 0;
    while (off < raw_len) {
        size_t n = raw_len - off > 65535 ? 65535 : raw_len - off;
        z[zp++] = off + n >= raw_len ? 1 : 0;
        z[zp++] = n & 0xff; z[zp++] = (n >> 8) & 0xff;
        z[zp++] = ~n & 0xff; z[zp++] = (~n >> 8) & 0xff;
        memcpy(z + zp, raw + off, n);
        zp += n; off += n;
    }
    uint32_t adler_a = 1, adler_b = 0;
    for (size_t i = 0; i < raw_len; i++) {
        adler_a = (adler_a + raw[i]) % 65521;
        adler_b = (adler_b + adler_a) % 65521;
    }
    uint32_t adler = (adler_b << 16) | adler_a;
    z[zp++] = adler >> 24; z[zp++] = adler >> 16;
    z[zp++] = adler >> 8; z[zp++] = adler;
    write_chunk(f, "IDAT", z, zp);
    write_chunk(f, "IEND", NULL, 0);
    free(raw); free(z);
    fclose(f);
    return 1;
}

/* ---- CGColor / CGContext public subset ---- */
static InaCGColor *cg_color_create_generic_rgb(double r, double g, double b, double a) {
    InaCGColor *c = calloc(1, sizeof(*c));
    c->c = (InaRGBA){r, g, b, a};
    c->refcount = 1;
    return c;
}
static InaCGColor *cg_color_retain(InaCGColor *c) {
    if (c) c->refcount++;
    return c;
}
static void cg_color_release(InaCGColor *c) {
    if (c && --c->refcount <= 0) free(c);
}
static InaCGContext *cg_bitmap_context_create(void *data, unsigned long w,
                                              unsigned long h, unsigned long bpc,
                                              unsigned long bpr, void *space,
                                              unsigned info) {
    (void)data; (void)bpc; (void)bpr; (void)space; (void)info;
    return ina_fb_create((int)w, (int)h);
}
static void cg_context_set_rgb_fill(InaCGContext *ctx, double r, double g, double b, double a) {
    if (ctx) ctx->fill = (InaRGBA){r, g, b, a};
}
static void cg_context_set_fill_color_with_color(InaCGContext *ctx, InaCGColor *c) {
    if (ctx && c) ctx->fill = c->c;
}
static void cg_context_fill_rect(InaCGContext *ctx, InaRect r) {
    if (ctx) ina_fb_fill_rect(ctx, r, ctx->fill);
}
static void cg_context_release(InaCGContext *ctx) { ina_fb_free(ctx); }
static InaCGContext *cg_context_retain(InaCGContext *ctx) { return ctx; }

struct InaSym { const char *name; void *addr; };
const struct InaSym ina_render_symbols[] = {
    {"_CGColorCreateGenericRGB", (void *)cg_color_create_generic_rgb},
    {"_CGColorRetain", (void *)cg_color_retain},
    {"_CGColorRelease", (void *)cg_color_release},
    {"_CGBitmapContextCreate", (void *)cg_bitmap_context_create},
    {"_CGContextSetRGBFillColor", (void *)cg_context_set_rgb_fill},
    {"_CGContextSetFillColorWithColor", (void *)cg_context_set_fill_color_with_color},
    {"_CGContextFillRect", (void *)cg_context_fill_rect},
    {"_CGContextRelease", (void *)cg_context_release},
    {"_CGContextRetain", (void *)cg_context_retain},
    {NULL, NULL},
};
const int ina_render_symbol_count =
    (int)(sizeof(ina_render_symbols) / sizeof(ina_render_symbols[0])) - 1;
