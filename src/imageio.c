/* Clean-room ImageIO + CGImage + UIImage subset.
   PNG decode is real (chunk parse, zlib inflate via dlopen libz,
   unfilter incl. Adam7, colour types 0/2/3/4/6, bit depths 1/2/4/8/16,
   PLTE/tRNS). PNG encode is real (adaptive filters, zlib deflate via
   dlopen, stored-block fallback when libz is absent).
   JPEG decode is real via dlopen libjpeg (classic jpeg_* API declared
   by us below; no jpeglib.h): the decompress struct is opaque, its
   version/structsize are probed with a setjmp error handler, and only
   the stable leading fields are touched (err, image_width/height,
   input_components, jpeg_color_space, out_color_space -- verified
   against libjpeg.so.8 / libjpeg-turbo layout). If no libjpeg is
   present, JPEG sources still report type/dimensions (SOF scan) but
   CreateImageAtIndex returns NULL and logs why. No JPEG encoder.
   Public API surface, our implementation. No Apple code. */
#define _GNU_SOURCE
#include "ina_ui.h"  /* shared InaImageFull layout */
#include "runtime.h"
#include <dlfcn.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- layouts owned by sibling files (must stay in sync) ---- */
/* corefoundation.c: InaCF {int type; long refcount; union{...}} */
enum { CF_STRING = 1, CF_NUMBER, CF_ARRAY, CF_DICT, CF_DATA, CF_BOOL,
       CF_ATTRSTR };
typedef struct {
    int type;
    long refcount;
    union {
        struct { char *utf8; long len; } str;
        struct { double d; long long ll; } num;
        struct { void **items; long count; } arr;
        struct { void **keys; void **vals; long count; } dict;
        struct { unsigned char *bytes; long len; } data;
        struct { int value; } boolean;
        struct { void *string; void *attrs; } attr;
        char _pad[24];
    } u;
} InaCFLayout;
extern int ina_cf_type(void *o);
extern const char *ina_cf_string_utf8(void *o);

/* Static CFString constants, same shape as kCFBooleanTrue in
   corefoundation.c: symbol address is &variable, value is the object. */
#define CFSTR_CONST(name, value)                                            \
    static InaCFLayout ina_const_##name = {                                 \
        CF_STRING, 1000000, .u.str = {(char *)(value), sizeof(value) - 1}}; \
    void *name = &ina_const_##name
CFSTR_CONST(kUTTypePNG, "public.png");
CFSTR_CONST(kUTTypeJPEG, "public.jpeg");
CFSTR_CONST(kUTTypeImage, "public.image");
CFSTR_CONST(kCGImagePropertyPixelWidth, "PixelWidth");
CFSTR_CONST(kCGImagePropertyPixelHeight, "PixelHeight");
CFSTR_CONST(kCGImagePropertyOrientation, "Orientation");
CFSTR_CONST(kCGImagePropertyColorModel, "ColorModel");
CFSTR_CONST(kCGImagePropertyDepth, "Depth");
CFSTR_CONST(kCGImagePropertyHasAlpha, "HasAlpha");
CFSTR_CONST(kCGImageSourceTypeIdentifierHint, "kCGImageSourceTypeIdentifierHint");

/* ---- generic CF/NS value extraction ---- */
static int is_cf(void *o) {
    /* CF objects start with a small type tag; NS objects start with
       an isa pointer. Without this, isa low bits alias a CF type. */
    if (!o || *(uintptr_t *)o > (uintptr_t)CF_ATTRSTR) return 0;
    int t = ina_cf_type(o);
    return t >= CF_STRING && t <= CF_ATTRSTR;
}
/* bytes of CFData or NSData; NULL if neither */
static const unsigned char *data_bytes(void *o, long *len_out) {
    if (!o) return NULL;
    if (is_cf(o)) {
        InaCFLayout *c = o;
        if (c->type != CF_DATA) return NULL;
        *len_out = c->u.data.len;
        return c->u.data.bytes;
    }
    if ((uintptr_t)*(void **)o < 4096) return NULL;
    InaIMP b = (InaIMP)ina_lookup_imp(*(void **)o, "bytes");
    InaIMP l = (InaIMP)ina_lookup_imp(*(void **)o, "length");
    if (!b || !l) return NULL;
    *len_out = (long)(uintptr_t)l(o, (void *)"length");
    return (const unsigned char *)b(o, (void *)"bytes");
}
static const char *string_utf8(void *o) {
    if (!o) return NULL;
    if (is_cf(o)) {
        InaCFLayout *c = o;
        if (c->type != CF_STRING && c->type != CF_ATTRSTR) return NULL;
        return ina_cf_string_utf8(o);
    }
    if ((uintptr_t)*(void **)o < 4096) return NULL;
    if (!ina_lookup_imp(*(void **)o, "UTF8String")) return NULL;
    return ina_nsstring_utf8(o);
}
/* create CF objects through the registry so guests get CF-typed
   values; fall back to NS constructors if CF is not linked in */
static void *make_cf_string(const char *s) {
    void *(*fn)(void *, const char *, unsigned) =
        (void *(*)(void *, const char *, unsigned))
            ina_lookup_symbol("_CFStringCreateWithCString");
    if (fn) return fn(NULL, s, 0x08000100u);
    return ina_nsstring_new(s, -1);
}
static void *make_cf_number_ll(long long v) {
    void *(*fn)(void *, int, const void *) =
        (void *(*)(void *, int, const void *))
            ina_lookup_symbol("_CFNumberCreate");
    if (fn) return fn(NULL, 4 /* kCFNumberSInt64Type */, &v);
    return ina_nsnumber_new_longlong(v);
}
static void *make_cf_dict(void **keys, void **vals, long count) {
    void *(*fn)(void *, const void **, const void **, long, const void *,
                const void *) =
        (void *(*)(void *, const void **, const void **, long, const void *,
                   const void *))ina_lookup_symbol("_CFDictionaryCreate");
    if (fn) return fn(NULL, (const void **)keys, (const void **)vals, count,
                      NULL, NULL);
    return ina_nsdictionary_new(keys, vals, count);
}
static void *cf_bool(int v) {
    void **slot = ina_lookup_symbol(v ? "_kCFBooleanTrue" : "_kCFBooleanFalse");
    if (slot) return *slot;
    return ina_nsnumber_new_longlong(v);
}

/* ---- CGImage ----
   The public layout is the shared InaCGImage from ina_ui.h
   {int width, height; unsigned char *pixels} so UIKit/UIImageView can
   draw what ImageIO decodes. Refcount/magic live after it; a registry
   of live images we created lets is_image() validate a pointer
   without reading past a bare InaCGImage made elsewhere. */
#define INA_IMAGE_MAGIC 0x494d4749 /* 'IMGI' */
typedef struct {
    InaCGImage base; /* width, height, pixels (RGBA8, non-premultiplied) */
    int magic;
    long refcount;
} InaImageFull;
static InaImageFull **live_images;
static long live_count, live_cap;
static int is_image(void *o) {
    if (!o) return 0;
    for (long i = 0; i < live_count; i++)
        if (live_images[i] == o) return 1;
    return 0;
}
static InaImageFull *image_new(unsigned w, unsigned h) {
    if (!w || !h || w > 32768 || h > 32768 ||
        (uint64_t)w * h > 100000000u)
        return NULL;
    InaImageFull *im = calloc(1, sizeof(*im));
    if (!im) return NULL;
    im->base.pixels = calloc((size_t)w * h, 4);
    if (!im->base.pixels) { free(im); return NULL; }
    if (live_count == live_cap) {
        long cap = live_cap ? live_cap * 2 : 16;
        InaImageFull **nb = realloc(live_images, sizeof(void *) * (size_t)cap);
        if (!nb) { free(im->base.pixels); free(im); return NULL; }
        live_images = nb;
        live_cap = cap;
    }
    live_images[live_count++] = im;
    im->magic = INA_IMAGE_MAGIC;
    im->refcount = 1;
    im->base.width = (int)w;
    im->base.height = (int)h;
    return im;
}
static unsigned long cg_image_width(void *o) {
    return is_image(o) ? ((InaImageFull *)o)->base.width : 0;
}
static unsigned long cg_image_height(void *o) {
    return is_image(o) ? ((InaImageFull *)o)->base.height : 0;
}
static unsigned long cg_image_bpc(void *o) { return is_image(o) ? 8 : 0; }
static unsigned long cg_image_bpp(void *o) { return is_image(o) ? 32 : 0; }
static unsigned long cg_image_bpr(void *o) {
    return is_image(o) ? (unsigned long)((InaImageFull *)o)->base.width * 4 : 0;
}
static unsigned cg_image_alpha(void *o) { return is_image(o) ? 3 : 0; }
static void *cg_image_colorspace(void *o) { (void)o; return NULL; }
static void *cg_image_retain(void *o) {
    if (is_image(o)) ((InaImageFull *)o)->refcount++;
    return o;
}
static void cg_image_release(void *o) {
    if (!is_image(o)) return;
    InaImageFull *im = o;
    if (--im->refcount <= 0) {
        for (long i = 0; i < live_count; i++)
            if (live_images[i] == im) {
                live_images[i] = live_images[--live_count];
                break;
            }
        free(im->base.pixels);
        free(im);
    }
}
typedef struct { double x, y; } InaPointF;
typedef struct { double width, height; } InaSizeF;
typedef struct { InaPointF origin; InaSizeF size; } InaRectF;
static void *cg_image_in_rect(void *o, InaRectF r) {
    if (!is_image(o)) return NULL;
    InaImageFull *src = o;
    long x0 = (long)r.origin.x, y0 = (long)r.origin.y;
    long w = (long)r.size.width, h = (long)r.size.height;
    if (x0 < 0) { w += x0; x0 = 0; }
    if (y0 < 0) { h += y0; y0 = 0; }
    if (x0 + w > (long)src->base.width) w = (long)src->base.width - x0;
    if (y0 + h > (long)src->base.height) h = (long)src->base.height - y0;
    if (w <= 0 || h <= 0) return NULL;
    InaImageFull *im = image_new((unsigned)w, (unsigned)h);
    if (!im) return NULL;
    for (long y = 0; y < h; y++)
        memcpy(im->base.pixels + (size_t)y * w * 4,
               src->base.pixels + ((size_t)(y0 + y) * src->base.width + x0) * 4,
               (size_t)w * 4);
    return im;
}

/* ---- zlib via dlopen (uncompress/compress2 only: stable ABI) ---- */
typedef int (*z_uncompress_fn)(unsigned char *, unsigned long *,
                               const unsigned char *, unsigned long);
typedef int (*z_compress2_fn)(unsigned char *, unsigned long *,
                              const unsigned char *, unsigned long, int);
typedef unsigned long (*z_bound_fn)(unsigned long);
static void *z_handle;
static int z_tried;
static void *z_sym(const char *name) {
    if (!z_tried) {
        z_tried = 1;
        const char *names[] = {"libz.so.1", "libz.so", NULL};
        for (int i = 0; names[i] && !z_handle; i++)
            z_handle = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
    }
    return z_handle ? dlsym(z_handle, name) : NULL;
}

/* ---- PNG decode ---- */
static uint32_t be32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}
typedef struct {
    unsigned width, height;
    int bit_depth, color_type, interlace;
} PngInfo;
static int png_parse_header(const unsigned char *d, long len, PngInfo *info) {
    static const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (len < 33 || memcmp(d, sig, 8)) return 0;
    if (memcmp(d + 12, "IHDR", 4) || be32(d + 8) != 13) return 0;
    info->width = be32(d + 16);
    info->height = be32(d + 20);
    info->bit_depth = d[24];
    info->color_type = d[25];
    info->interlace = d[28];
    return info->width && info->height;
}
static int png_channels(int color_type) {
    switch (color_type) {
    case 0: return 1;
    case 2: return 3;
    case 3: return 1;
    case 4: return 2;
    case 6: return 4;
    default: return 0;
    }
}
static unsigned char paeth(int a, int b, int c) {
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return (unsigned char)(pa <= pb && pa <= pc ? a : pb <= pc ? b : c);
}
/* unfilter one pass in place; rows are filter-byte + rowbytes */
static int png_unfilter(unsigned char *raw, unsigned w, unsigned h,
                        int channels, int bit_depth) {
    size_t rowbytes = ((size_t)w * channels * bit_depth + 7) / 8;
    size_t bpp = ((size_t)channels * bit_depth + 7) / 8;
    if (bpp < 1) bpp = 1;
    for (unsigned y = 0; y < h; y++) {
        unsigned char *row = raw + y * (1 + rowbytes);
        unsigned char *prev = y ? row - (1 + rowbytes) : NULL;
        int filter = row[0];
        unsigned char *px = row + 1;
        for (size_t i = 0; i < rowbytes; i++) {
            int a = i >= bpp ? px[i - bpp] : 0;
            int b = prev ? prev[1 + i] : 0;
            int c = prev && i >= bpp ? prev[1 + i - bpp] : 0;
            int v = px[i];
            switch (filter) {
            case 0: break;
            case 1: v += a; break;
            case 2: v += b; break;
            case 3: v += (a + b) / 2; break;
            case 4: v += paeth(a, b, c); break;
            default: return 0;
            }
            px[i] = (unsigned char)v;
        }
    }
    return 1;
}
/* sample (channel ch) of pixel x in an unfiltered row, scaled to 8 bit;
   raw_sample returns the unscaled value for tRNS comparison */
static unsigned png_sample(const unsigned char *row, unsigned x, int ch,
                           int channels, int bit_depth, int scale) {
    size_t bitpos = ((size_t)x * channels + ch) * bit_depth;
    unsigned v;
    if (bit_depth == 16) {
        v = (row[bitpos / 8] << 8) | row[bitpos / 8 + 1];
        return scale ? v >> 8 : v;
    }
    if (bit_depth == 8) return row[bitpos / 8];
    int shift = 8 - bit_depth - (int)(bitpos % 8);
    v = (row[bitpos / 8] >> shift) & ((1u << bit_depth) - 1);
    if (!scale) return v;
    return v * 255 / ((1u << bit_depth) - 1);
}
static InaImageFull *png_decode(const unsigned char *d, long len) {
    PngInfo info;
    if (!png_parse_header(d, len, &info)) return NULL;
    int channels = png_channels(info.color_type);
    if (!channels) return NULL;
    if (info.bit_depth != 1 && info.bit_depth != 2 &&
        info.bit_depth != 4 && info.bit_depth != 8 && info.bit_depth != 16)
        return NULL;
    if (info.color_type == 3 && info.bit_depth == 16) return NULL;
    if ((info.color_type == 2 || info.color_type == 4 ||
         info.color_type == 6) && info.bit_depth < 8)
        return NULL;
    unsigned char palette[256][3];
    unsigned char pal_alpha[256];
    int pal_count = 0, has_trns = 0;
    unsigned trns_gray = 0, trns_rgb[3] = {0, 0, 0};
    memset(pal_alpha, 255, sizeof(pal_alpha));
    unsigned char *idat = NULL;
    size_t idat_len = 0, idat_cap = 0;
    long pos = 8;
    int saw_iend = 0;
    while (pos + 12 <= len) {
        uint32_t clen = be32(d + pos);
        const unsigned char *type = d + pos + 4;
        const unsigned char *body = d + pos + 8;
        if ((long)clen > len - pos - 12) break;
        if (!memcmp(type, "PLTE", 4)) {
            pal_count = (int)(clen / 3);
            if (pal_count > 256) pal_count = 256;
            memcpy(palette, body, (size_t)pal_count * 3);
        } else if (!memcmp(type, "tRNS", 4)) {
            has_trns = 1;
            if (info.color_type == 3) {
                size_t n = clen > 256 ? 256 : clen;
                memcpy(pal_alpha, body, n);
            } else if (info.color_type == 0 && clen >= 2) {
                trns_gray = (body[0] << 8) | body[1];
            } else if (info.color_type == 2 && clen >= 6) {
                for (int i = 0; i < 3; i++)
                    trns_rgb[i] = (body[2 * i] << 8) | body[2 * i + 1];
            }
        } else if (!memcmp(type, "IDAT", 4)) {
            if (idat_len + clen > idat_cap) {
                idat_cap = (idat_len + clen) * 2 + 64;
                idat = realloc(idat, idat_cap);
                if (!idat) return NULL;
            }
            memcpy(idat + idat_len, body, clen);
            idat_len += clen;
        } else if (!memcmp(type, "IEND", 4)) {
            saw_iend = 1;
            break;
        }
        pos += 12 + (long)clen;
    }
    if (!idat_len || (info.color_type == 3 && !pal_count)) {
        free(idat);
        return NULL;
    }
    (void)saw_iend;
    /* expected inflated size, Adam7 passes included */
    static const int ax[7] = {0, 4, 0, 2, 0, 1, 0};
    static const int ay[7] = {0, 0, 4, 0, 2, 0, 1};
    static const int adx[7] = {8, 8, 4, 4, 2, 2, 1};
    static const int ady[7] = {8, 8, 8, 4, 4, 2, 2};
    int passes = info.interlace == 1 ? 7 : 1;
    size_t raw_len = 0;
    unsigned pass_w[7], pass_h[7];
    for (int p = 0; p < passes; p++) {
        unsigned pw = passes == 1 ? info.width
                      : (info.width > (unsigned)ax[p]
                             ? (info.width - ax[p] + adx[p] - 1) / adx[p] : 0);
        unsigned ph = passes == 1 ? info.height
                      : (info.height > (unsigned)ay[p]
                             ? (info.height - ay[p] + ady[p] - 1) / ady[p] : 0);
        pass_w[p] = pw;
        pass_h[p] = ph;
        if (pw && ph)
            raw_len += (size_t)ph *
                       (1 + ((size_t)pw * channels * info.bit_depth + 7) / 8);
    }
    if (!raw_len || raw_len > (size_t)512 * 1024 * 1024) {
        free(idat);
        return NULL;
    }
    z_uncompress_fn uncompress_fn = (z_uncompress_fn)z_sym("uncompress");
    if (!uncompress_fn) {
        fprintf(stderr, "[ina] PNG decode needs libz (dlopen failed)\n");
        free(idat);
        return NULL;
    }
    unsigned char *raw = malloc(raw_len);
    unsigned long out_len = raw_len;
    int zr = raw ? uncompress_fn(raw, &out_len, idat, idat_len) : -1;
    free(idat);
    if (zr != 0 || out_len != raw_len) { free(raw); return NULL; }
    InaImageFull *im = image_new(info.width, info.height);
    if (!im) { free(raw); return NULL; }
    size_t offset = 0;
    for (int p = 0; p < passes; p++) {
        unsigned pw = pass_w[p], ph = pass_h[p];
        if (!pw || !ph) continue;
        size_t rowbytes = ((size_t)pw * channels * info.bit_depth + 7) / 8;
        unsigned char *pass_raw = raw + offset;
        offset += (size_t)ph * (1 + rowbytes);
        if (!png_unfilter(pass_raw, pw, ph, channels, info.bit_depth)) {
            cg_image_release(im);
            free(raw);
            return NULL;
        }
        for (unsigned y = 0; y < ph; y++) {
            const unsigned char *row = pass_raw + y * (1 + rowbytes) + 1;
            unsigned dy = passes == 1 ? y : ay[p] + y * ady[p];
            for (unsigned x = 0; x < pw; x++) {
                unsigned dx = passes == 1 ? x : ax[p] + x * adx[p];
                unsigned char *px =
                    im->base.pixels + ((size_t)dy * info.width + dx) * 4;
                int bd = info.bit_depth;
                switch (info.color_type) {
                case 0: {
                    unsigned g = png_sample(row, x, 0, 1, bd, 1);
                    px[0] = px[1] = px[2] = (unsigned char)g;
                    px[3] = has_trns &&
                                    png_sample(row, x, 0, 1, bd, 0) == trns_gray
                                ? 0 : 255;
                    break;
                }
                case 2: {
                    for (int i = 0; i < 3; i++)
                        px[i] = (unsigned char)png_sample(row, x, i, 3, bd, 1);
                    px[3] = 255;
                    if (has_trns) {
                        int match = 1;
                        for (int i = 0; i < 3; i++)
                            if (png_sample(row, x, i, 3, bd, 0) != trns_rgb[i])
                                match = 0;
                        if (match) px[3] = 0;
                    }
                    break;
                }
                case 3: {
                    unsigned idx = png_sample(row, x, 0, 1, bd, 0);
                    if (idx >= (unsigned)pal_count) idx = 0;
                    px[0] = palette[idx][0];
                    px[1] = palette[idx][1];
                    px[2] = palette[idx][2];
                    px[3] = pal_alpha[idx];
                    break;
                }
                case 4: {
                    unsigned g = png_sample(row, x, 0, 2, bd, 1);
                    px[0] = px[1] = px[2] = (unsigned char)g;
                    px[3] = (unsigned char)png_sample(row, x, 1, 2, bd, 1);
                    break;
                }
                default: /* 6 */
                    for (int i = 0; i < 4; i++)
                        px[i] = (unsigned char)png_sample(row, x, i, 4, bd, 1);
                    break;
                }
            }
        }
    }
    free(raw);
    return im;
}

/* ---- PNG encode ---- */
static uint32_t png_crc32(const unsigned char *buf, size_t len) {
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < len; i++) {
        c ^= buf[i];
        for (int k = 0; k < 8; k++)
            c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
    }
    return c ^ 0xffffffffu;
}
typedef struct { unsigned char *buf; size_t len, cap; } ByteBuf;
static int bb_put(ByteBuf *b, const void *data, size_t n) {
    if (b->len + n > b->cap) {
        size_t cap = (b->len + n) * 2 + 64;
        unsigned char *nb = realloc(b->buf, cap);
        if (!nb) return 0;
        b->buf = nb;
        b->cap = cap;
    }
    memcpy(b->buf + b->len, data, n);
    b->len += n;
    return 1;
}
static int bb_chunk(ByteBuf *b, const char *type, const unsigned char *data,
                    size_t n) {
    unsigned char hdr[8] = {(unsigned char)(n >> 24), (unsigned char)(n >> 16),
                            (unsigned char)(n >> 8), (unsigned char)n,
                            (unsigned char)type[0], (unsigned char)type[1],
                            (unsigned char)type[2], (unsigned char)type[3]};
    if (!bb_put(b, hdr, 8)) return 0;
    size_t crc_start = b->len - 4;
    if (n && !bb_put(b, data, n)) return 0;
    uint32_t crc = png_crc32(b->buf + crc_start, 4 + n);
    unsigned char cb[4] = {(unsigned char)(crc >> 24),
                           (unsigned char)(crc >> 16),
                           (unsigned char)(crc >> 8), (unsigned char)crc};
    return bb_put(b, cb, 4);
}
/* filtered scanlines, per-row filter chosen by min sum of |signed byte| */
static unsigned char *png_filter_rows(InaImageFull *im, size_t *out_len) {
    size_t rowbytes = (size_t)im->base.width * 4;
    size_t raw_len = (size_t)im->base.height * (1 + rowbytes);
    unsigned char *raw = malloc(raw_len);
    unsigned char *cand = malloc(rowbytes);
    if (!raw || !cand) { free(raw); free(cand); return NULL; }
    for (int y = 0; y < im->base.height; y++) {
        const unsigned char *row = im->base.pixels + (size_t)y * rowbytes;
        const unsigned char *prev = y ? row - rowbytes : NULL;
        int best_filter = 0;
        unsigned long best_score = ~0ul;
        unsigned char *dst = raw + y * (1 + rowbytes);
        for (int f = 0; f <= 4; f++) {
            unsigned long score = 0;
            for (size_t i = 0; i < rowbytes; i++) {
                int a = i >= 4 ? row[i - 4] : 0;
                int b = prev ? prev[i] : 0;
                int c = prev && i >= 4 ? prev[i - 4] : 0;
                int pred = f == 0 ? 0 : f == 1 ? a : f == 2 ? b
                           : f == 3 ? (a + b) / 2 : paeth(a, b, c);
                unsigned char v = (unsigned char)(row[i] - pred);
                cand[i] = v;
                score += v < 128 ? v : 256 - v;
            }
            if (score < best_score) {
                best_score = score;
                best_filter = f;
                memcpy(dst + 1, cand, rowbytes);
                if (f == 0 && !prev) break;
            }
        }
        dst[0] = (unsigned char)best_filter;
    }
    free(cand);
    *out_len = raw_len;
    return raw;
}
static int png_encode(InaImageFull *im, ByteBuf *out) {
    static const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    unsigned char ihdr[13] = {0};
    ihdr[0] = (unsigned char)(im->base.width >> 24);
    ihdr[1] = (unsigned char)(im->base.width >> 16);
    ihdr[2] = (unsigned char)(im->base.width >> 8);
    ihdr[3] = (unsigned char)im->base.width;
    ihdr[4] = (unsigned char)(im->base.height >> 24);
    ihdr[5] = (unsigned char)(im->base.height >> 16);
    ihdr[6] = (unsigned char)(im->base.height >> 8);
    ihdr[7] = (unsigned char)im->base.height;
    ihdr[8] = 8; /* bit depth */
    ihdr[9] = 6; /* RGBA */
    if (!bb_put(out, sig, 8) || !bb_chunk(out, "IHDR", ihdr, 13)) return 0;
    size_t raw_len = 0;
    unsigned char *raw = png_filter_rows(im, &raw_len);
    if (!raw) return 0;
    unsigned char *z = NULL;
    size_t z_len = 0;
    z_compress2_fn compress2_fn = (z_compress2_fn)z_sym("compress2");
    z_bound_fn bound_fn = (z_bound_fn)z_sym("compressBound");
    if (compress2_fn && bound_fn) {
        unsigned long cap = bound_fn(raw_len);
        z = malloc(cap);
        unsigned long zl = cap;
        if (z && compress2_fn(z, &zl, raw, raw_len, 6) == 0)
            z_len = zl;
        else { free(z); z = NULL; }
    }
    if (!z) {
        /* stored-block zlib stream (same approach as render.c) */
        size_t blocks = (raw_len + 65534) / 65535;
        z = malloc(2 + raw_len + blocks * 5 + 4);
        if (!z) { free(raw); return 0; }
        size_t zp = 0, off = 0;
        z[zp++] = 0x78;
        z[zp++] = 0x01;
        while (off < raw_len) {
            size_t n = raw_len - off > 65535 ? 65535 : raw_len - off;
            z[zp++] = off + n >= raw_len ? 1 : 0;
            z[zp++] = (unsigned char)n;
            z[zp++] = (unsigned char)(n >> 8);
            z[zp++] = (unsigned char)~n;
            z[zp++] = (unsigned char)~(n >> 8);
            memcpy(z + zp, raw + off, n);
            zp += n;
            off += n;
        }
        uint32_t aa = 1, ab = 0;
        for (size_t i = 0; i < raw_len; i++) {
            aa = (aa + raw[i]) % 65521;
            ab = (ab + aa) % 65521;
        }
        uint32_t adler = (ab << 16) | aa;
        z[zp++] = (unsigned char)(adler >> 24);
        z[zp++] = (unsigned char)(adler >> 16);
        z[zp++] = (unsigned char)(adler >> 8);
        z[zp++] = (unsigned char)adler;
        z_len = zp;
    }
    free(raw);
    int ok = bb_chunk(out, "IDAT", z, z_len) && bb_chunk(out, "IEND", NULL, 0);
    free(z);
    return ok;
}

/* ---- JPEG: dimensions from SOF, pixels via dlopen libjpeg ---- */
static int jpeg_parse_header(const unsigned char *d, long len,
                             unsigned *w, unsigned *h) {
    if (len < 4 || d[0] != 0xff || d[1] != 0xd8) return 0;
    long pos = 2;
    while (pos + 4 <= len) {
        if (d[pos] != 0xff) { pos++; continue; }
        unsigned marker = d[pos + 1];
        if (marker == 0xd9 || marker == 0xda) break;
        if (marker >= 0xd0 && marker <= 0xd8) { pos += 2; continue; }
        unsigned seglen = (d[pos + 2] << 8) | d[pos + 3];
        if (seglen < 2 || pos + 2 + (long)seglen > len) return 0;
        /* SOF0..SOF15 except DHT(C4), JPG(C8), DAC(CC) */
        if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 &&
            marker != 0xc8 && marker != 0xcc) {
            if (seglen < 7) return 0;
            *h = (d[pos + 5] << 8) | d[pos + 6];
            *w = (d[pos + 7] << 8) | d[pos + 8];
            return *w && *h;
        }
        pos += 2 + seglen;
    }
    return 0;
}
/* Classic libjpeg API, declared by us (no jpeglib.h). The decompress
   struct stays opaque: jpeg_CreateDecompress validates the version
   and struct size we pass, so probe both; a mismatch calls error_exit
   before allocating, which our handler turns into a longjmp retry. */
typedef struct {
    void *fns[64]; /* jpeg_error_mgr: error_exit is fns[0] */
    jmp_buf jb;
} InaJpegError;
static void jpeg_error_exit(void *cinfo) {
    InaJpegError *e = *(InaJpegError **)cinfo; /* cinfo->err */
    longjmp(e->jb, 1);
}
static void jpeg_noop_message(void *cinfo, int level) {
    (void)cinfo; (void)level;
}
typedef struct {
    void *handle;
    void *(*std_error)(void *);
    void (*create_decompress)(void *, int, size_t);
    void (*mem_src)(void *, const unsigned char *, unsigned long);
    int (*read_header)(void *, int);
    int (*start_decompress)(void *);
    unsigned (*read_scanlines)(void *, unsigned char **, unsigned);
    int (*finish_decompress)(void *);
    void (*destroy_decompress)(void *);
    int version;
    size_t structsize;
    int tried, ok;
} JpegLib;
static JpegLib jpeg_lib;
static int jpeg_probe(void) {
    if (jpeg_lib.tried) return jpeg_lib.ok;
    jpeg_lib.tried = 1;
    const char *names[] = {"libjpeg.so.8", "libjpeg.so.62", "libjpeg.so",
                           "libjpeg-turbo.so", NULL};
    for (int i = 0; names[i] && !jpeg_lib.handle; i++)
        jpeg_lib.handle = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
    if (!jpeg_lib.handle) return 0;
    void *h = jpeg_lib.handle;
    jpeg_lib.std_error = (void *(*)(void *))dlsym(h, "jpeg_std_error");
    jpeg_lib.create_decompress =
        (void (*)(void *, int, size_t))dlsym(h, "jpeg_CreateDecompress");
    jpeg_lib.mem_src = (void (*)(void *, const unsigned char *,
                                 unsigned long))dlsym(h, "jpeg_mem_src");
    jpeg_lib.read_header = (int (*)(void *, int))dlsym(h, "jpeg_read_header");
    jpeg_lib.start_decompress =
        (int (*)(void *))dlsym(h, "jpeg_start_decompress");
    jpeg_lib.read_scanlines = (unsigned (*)(void *, unsigned char **,
                                            unsigned))
        dlsym(h, "jpeg_read_scanlines");
    jpeg_lib.finish_decompress =
        (int (*)(void *))dlsym(h, "jpeg_finish_decompress");
    jpeg_lib.destroy_decompress =
        (void (*)(void *))dlsym(h, "jpeg_destroy_decompress");
    if (!jpeg_lib.std_error || !jpeg_lib.create_decompress ||
        !jpeg_lib.mem_src || !jpeg_lib.read_header ||
        !jpeg_lib.start_decompress || !jpeg_lib.read_scanlines ||
        !jpeg_lib.destroy_decompress)
        return 0;
    /* known-good first (libjpeg-turbo jpeg8: 80/656), then scan */
    static const struct { int v; size_t s; } known[] = {
        {80, 656}, {62, 632}, {90, 656}, {100, 656}, {62, 656}, {80, 632}};
    static const int versions[] = {80, 62, 90, 100, 61, 70};
    for (int pass = 0; pass < 2 && !jpeg_lib.ok; pass++) {
        size_t total = pass == 0 ? sizeof(known) / sizeof(known[0])
                                 : 6 * ((1400 - 400) / 8 + 1);
        for (size_t i = 0; i < total && !jpeg_lib.ok; i++) {
            int v;
            size_t s;
            if (pass == 0) { v = known[i].v; s = known[i].s; }
            else {
                v = versions[i / ((1400 - 400) / 8 + 1)];
                s = 400 + (i % ((1400 - 400) / 8 + 1)) * 8;
            }
            char *cinfo = calloc(1, 4096);
            InaJpegError *err = calloc(1, sizeof(*err));
            if (!cinfo || !err) { free(cinfo); free(err); return 0; }
            *(void **)cinfo = jpeg_lib.std_error(err);
            err->fns[0] = (void *)jpeg_error_exit;
            err->fns[1] = (void *)jpeg_noop_message; /* emit_message */
            err->fns[2] = (void *)jpeg_noop_message; /* output_message */
            if (setjmp(err->jb)) { free(cinfo); free(err); continue; }
            jpeg_lib.create_decompress(cinfo, v, s);
            jpeg_lib.version = v;
            jpeg_lib.structsize = s;
            jpeg_lib.ok = 1;
            jpeg_lib.destroy_decompress(cinfo);
            free(cinfo);
            free(err);
        }
    }
    return jpeg_lib.ok;
}
static InaImageFull *jpeg_decode(const unsigned char *d, long len) {
    unsigned hw = 0, hh = 0;
    if (!jpeg_parse_header(d, len, &hw, &hh)) return NULL;
    if (!jpeg_probe()) {
        fprintf(stderr,
                "[ina] JPEG decode unavailable: no usable libjpeg "
                "(dimensions %ux%u known, pixels not decoded)\n", hw, hh);
        return NULL;
    }
    char *cinfo = calloc(1, 4096);
    InaJpegError *err = calloc(1, sizeof(*err));
    InaImageFull *im = NULL;
    unsigned char *row = NULL;
    int created = 0;
    if (!cinfo || !err) { free(cinfo); free(err); return NULL; }
    *(void **)cinfo = jpeg_lib.std_error(err);
    err->fns[0] = (void *)jpeg_error_exit;
    err->fns[1] = (void *)jpeg_noop_message;
    err->fns[2] = (void *)jpeg_noop_message;
    if (setjmp(err->jb)) {
        if (created) jpeg_lib.destroy_decompress(cinfo);
        cg_image_release(im);
        free(row);
        free(cinfo);
        free(err);
        return NULL;
    }
    jpeg_lib.create_decompress(cinfo, jpeg_lib.version, jpeg_lib.structsize);
    created = 1;
    jpeg_lib.mem_src(cinfo, d, (unsigned long)len);
    if (jpeg_lib.read_header(cinfo, 1) != 1) longjmp(err->jb, 1);
    /* stable leading fields (verified libjpeg-turbo layout):
       48 image_width, 52 image_height, 56 input_components,
       60 jpeg_color_space, 64 out_color_space, 68/72 scale 1/1 */
    unsigned w = *(unsigned *)(cinfo + 48);
    unsigned h = *(unsigned *)(cinfo + 52);
    int in_comp = *(int *)(cinfo + 56);
    if (!w || !h || w > 32768 || h > 32768) longjmp(err->jb, 1);
    int out_comp;
    int layout_ok = *(int *)(cinfo + 64) >= 0 && *(int *)(cinfo + 64) <= 16 &&
                    *(unsigned *)(cinfo + 68) == 1 &&
                    *(unsigned *)(cinfo + 72) == 1;
    if (layout_ok) {
        /* JCS_GRAYSCALE=1, JCS_RGB=2, JCS_CMYK=4 */
        int want = in_comp == 1 ? 1 : in_comp == 4 ? 4 : 2;
        *(int *)(cinfo + 64) = want;
        out_comp = want == 1 ? 1 : want == 4 ? 4 : 3;
    } else {
        out_comp = in_comp == 1 ? 1 : in_comp == 4 ? 4 : 3;
    }
    if (!jpeg_lib.start_decompress(cinfo)) longjmp(err->jb, 1);
    im = image_new(w, h);
    row = malloc((size_t)w * out_comp);
    if (!im || !row) longjmp(err->jb, 1);
    for (unsigned y = 0; y < h; y++) {
        unsigned char *rp = row;
        if (jpeg_lib.read_scanlines(cinfo, &rp, 1) != 1)
            longjmp(err->jb, 1);
        unsigned char *px = im->base.pixels + (size_t)y * w * 4;
        for (unsigned x = 0; x < w; x++) {
            const unsigned char *s = row + (size_t)x * out_comp;
            if (out_comp == 1) {
                px[0] = px[1] = px[2] = s[0];
            } else if (out_comp == 4) { /* CMYK, Adobe inversion ignored */
                px[0] = (unsigned char)(s[0] * s[3] / 255);
                px[1] = (unsigned char)(s[1] * s[3] / 255);
                px[2] = (unsigned char)(s[2] * s[3] / 255);
            } else {
                px[0] = s[0]; px[1] = s[1]; px[2] = s[2];
            }
            px[3] = 255;
            px += 4;
        }
    }
    if (jpeg_lib.finish_decompress) jpeg_lib.finish_decompress(cinfo);
    jpeg_lib.destroy_decompress(cinfo);
    free(row);
    free(cinfo);
    free(err);
    return im;
}

/* ---- CGImageSource ---- */
#define INA_SOURCE_MAGIC 0x494d4753 /* 'IMGS' */
enum { FMT_UNKNOWN = 0, FMT_PNG, FMT_JPEG };
typedef struct {
    int magic;
    long refcount;
    unsigned char *data;
    long len;
    int format;
    unsigned width, height;
} InaImageSource;
static void *source_create_with_data(void *alloc, void *data, void *options) {
    (void)alloc; (void)options;
    long len = 0;
    const unsigned char *bytes = data_bytes(data, &len);
    if (!bytes || len <= 0) return NULL;
    InaImageSource *src = calloc(1, sizeof(*src));
    if (!src) return NULL;
    src->data = malloc((size_t)len);
    if (!src->data) { free(src); return NULL; }
    memcpy(src->data, bytes, (size_t)len);
    src->magic = INA_SOURCE_MAGIC;
    src->refcount = 1;
    src->len = len;
    PngInfo info;
    if (png_parse_header(src->data, len, &info)) {
        src->format = FMT_PNG;
        src->width = info.width;
        src->height = info.height;
    } else if (jpeg_parse_header(src->data, len, &src->width, &src->height)) {
        src->format = FMT_JPEG;
    }
    return src;
}
static int is_source(void *o) {
    return o && ((InaImageSource *)o)->magic == INA_SOURCE_MAGIC;
}
static unsigned long source_get_count(void *o) {
    return is_source(o) && ((InaImageSource *)o)->format != FMT_UNKNOWN ? 1 : 0;
}
static void *source_get_type(void *o) {
    if (!is_source(o)) return NULL;
    InaImageSource *src = o;
    return src->format == FMT_PNG ? kUTTypePNG
           : src->format == FMT_JPEG ? kUTTypeJPEG : NULL;
}
static void *source_create_image(void *o, unsigned long index, void *options) {
    (void)options;
    if (!is_source(o) || index != 0) return NULL;
    InaImageSource *src = o;
    if (src->format == FMT_PNG) return png_decode(src->data, src->len);
    if (src->format == FMT_JPEG) return jpeg_decode(src->data, src->len);
    return NULL;
}
static void *source_copy_properties(void *o, unsigned long index,
                                    void *options) {
    (void)options;
    if (!is_source(o) || index != 0 ||
        ((InaImageSource *)o)->format == FMT_UNKNOWN)
        return NULL;
    InaImageSource *src = o;
    void *keys[6] = {kCGImagePropertyPixelWidth, kCGImagePropertyPixelHeight,
                     kCGImagePropertyOrientation, kCGImagePropertyColorModel,
                     kCGImagePropertyDepth, kCGImagePropertyHasAlpha};
    void *vals[6] = {make_cf_number_ll(src->width),
                     make_cf_number_ll(src->height), make_cf_number_ll(1),
                     make_cf_string("RGB"), make_cf_number_ll(8),
                     cf_bool(src->format == FMT_PNG)};
    return make_cf_dict(keys, vals, 6);
}
static void *source_retain(void *o) {
    if (is_source(o)) ((InaImageSource *)o)->refcount++;
    return o;
}
static void source_release(void *o) {
    if (!is_source(o)) return;
    InaImageSource *src = o;
    if (--src->refcount <= 0) { free(src->data); free(src); }
}

/* ---- CGImageDestination (PNG into NSMutableData) ---- */
#define INA_DEST_MAGIC 0x494d4744 /* 'IMGD' */
typedef struct {
    int magic;
    long refcount;
    void *mut_data; /* NSMutableData, not retained (guest owns it) */
    int format;
    long capacity;
    InaImageFull **images;
    long count;
} InaImageDest;
static void *dest_create_with_data(void *data, void *type,
                                   unsigned long count, void *options) {
    (void)options;
    if (!data || count == 0) return NULL;
    const char *t = string_utf8(type);
    int format = FMT_UNKNOWN;
    if (t && (strstr(t, "png") || strstr(t, "PNG"))) format = FMT_PNG;
    else if (t && (strstr(t, "jpeg") || strstr(t, "jpg") ||
                   strstr(t, "JPEG")))
        format = FMT_JPEG;
    if (format == FMT_UNKNOWN) return NULL;
    InaImageDest *dst = calloc(1, sizeof(*dst));
    if (!dst) return NULL;
    dst->images = calloc(count, sizeof(void *));
    if (!dst->images) { free(dst); return NULL; }
    dst->magic = INA_DEST_MAGIC;
    dst->refcount = 1;
    dst->mut_data = data;
    dst->format = format;
    dst->capacity = (long)count;
    return dst;
}
static int is_dest(void *o) {
    return o && ((InaImageDest *)o)->magic == INA_DEST_MAGIC;
}
static void dest_add_image(void *o, void *image, void *properties) {
    (void)properties;
    if (!is_dest(o) || !is_image(image)) return;
    InaImageDest *dst = o;
    if (dst->count >= dst->capacity) return;
    cg_image_retain(image);
    dst->images[dst->count++] = image;
}
static int dest_finalize(void *o) {
    if (!is_dest(o)) return 0;
    InaImageDest *dst = o;
    if (dst->count == 0) return 0;
    if (dst->format != FMT_PNG) {
        fprintf(stderr, "[ina] CGImageDestination: only PNG encode is "
                        "implemented (JPEG encode unavailable)\n");
        return 0;
    }
    if (dst->count > 1)
        fprintf(stderr, "[ina] CGImageDestination: PNG holds one image, "
                        "encoding the first of %ld\n", dst->count);
    ByteBuf out = {0};
    if (!png_encode(dst->images[0], &out)) { free(out.buf); return 0; }
    int ok = 0;
    void *md = dst->mut_data;
    if (md && !is_cf(md) && (uintptr_t)*(void **)md >= 4096) {
        InaIMP append = (InaIMP)ina_lookup_imp(*(void **)md,
                                               "appendBytes:length:");
        if (append) {
            void (*append_fn)(void *, void *, const void *, unsigned long);
            memcpy(&append_fn, &append, sizeof(append_fn));
            append_fn(md, (void *)"appendBytes:length:", out.buf, out.len);
            ok = 1;
        }
    }
    if (!ok)
        fprintf(stderr, "[ina] CGImageDestination: target is not an "
                        "NSMutableData, cannot append PNG bytes\n");
    free(out.buf);
    return ok;
}
static void *dest_retain(void *o) {
    if (is_dest(o)) ((InaImageDest *)o)->refcount++;
    return o;
}
static void dest_release(void *o) {
    if (!is_dest(o)) return;
    InaImageDest *dst = o;
    if (--dst->refcount <= 0) {
        for (long i = 0; i < dst->count; i++) cg_image_release(dst->images[i]);
        free(dst->images);
        free(dst);
    }
}

/* ---- UIImage ----
   uikit.c owns the UIImage class (ina_def_UIImage, layout
   {isa, cg_image, scale} in ina_ui.h, cg_image not owned). ImageIO
   adds the data-decoding methods by merging them into that class
   definition at constructor time, before ina_runtime_init wires the
   method lists. If uikit.c is not linked (weak symbol absent), a
   fallback class with the same layout is registered instead.
   Images decoded here are owned by the UIImage (released in dealloc);
   a cg_image wrapped by uikit.c's imageWithCGImage: is not, so owned
   instances are tracked explicitly. */
typedef struct {
    void *isa;
    void *cg_image; /* InaCGImage* */
    double scale;
} InaUIImageLayout;
extern InaHostClassDef ina_def_UIImage __attribute__((weak));
static void **owned_uiimages;
static long owned_count, owned_cap;
static void uiimage_mark_owned(void *u) {
    if (owned_count == owned_cap) {
        long cap = owned_cap ? owned_cap * 2 : 16;
        void **nb = realloc(owned_uiimages, sizeof(void *) * (size_t)cap);
        if (!nb) return; /* leak rather than crash */
        owned_uiimages = nb;
        owned_cap = cap;
    }
    owned_uiimages[owned_count++] = u;
}
static int uiimage_take_owned(void *u) {
    for (long i = 0; i < owned_count; i++)
        if (owned_uiimages[i] == u) {
            owned_uiimages[i] = owned_uiimages[--owned_count];
            return 1;
        }
    return 0;
}
static void *uiimage_from_cgimage(InaClass *cls, InaImageFull *im,
                                  double scale) {
    if (!im) return NULL;
    if (!cls) cls = ina_class_named("UIImage");
    if (!cls) { cg_image_release(im); return NULL; }
    InaUIImageLayout *u = ina_alloc_object(cls);
    if (!u) { cg_image_release(im); return NULL; }
    u->cg_image = im;
    u->scale = scale > 0 ? scale : 1;
    uiimage_mark_owned(u);
    return u;
}
static void *uiimage_with_data_scale(InaClass *cls, void *sel, void *data,
                                     double scale) {
    (void)sel;
    void *src = source_create_with_data(NULL, data, NULL);
    if (!src) return NULL;
    InaImageFull *im = source_create_image(src, 0, NULL);
    source_release(src);
    return uiimage_from_cgimage(cls, im, scale);
}
static void *uiimage_with_data(InaClass *cls, void *sel, void *data) {
    return uiimage_with_data_scale(cls, sel, data, 1);
}
static void *uiimage_init_data_scale(void *self, void *sel, void *data,
                                     double scale) {
    (void)sel;
    void *src = source_create_with_data(NULL, data, NULL);
    InaImageFull *im = src ? source_create_image(src, 0, NULL) : NULL;
    if (src) source_release(src);
    if (!im) return NULL; /* init failure; object leaks like other subsets */
    InaUIImageLayout *u = self;
    u->cg_image = im;
    u->scale = scale > 0 ? scale : 1;
    uiimage_mark_owned(u);
    return self;
}
static void *uiimage_init_data(void *self, void *sel, void *data) {
    return uiimage_init_data_scale(self, sel, data, 1);
}
static void *uiimage_cgimage(void *self, void *sel) {
    (void)sel;
    return ((InaUIImageLayout *)self)->cg_image;
}
static InaSizeF uiimage_size(void *self, void *sel) {
    (void)sel;
    InaUIImageLayout *u = self;
    InaSizeF s = {0, 0};
    InaCGImage *cg = u->cg_image;
    if (cg) {
        double sc = u->scale > 0 ? u->scale : 1;
        s.width = cg->width / sc;
        s.height = cg->height / sc;
    }
    return s;
}
static double uiimage_scale(void *self, void *sel) {
    (void)sel;
    double sc = ((InaUIImageLayout *)self)->scale;
    return sc > 0 ? sc : 1;
}
static long uiimage_orientation(void *self, void *sel) {
    (void)self; (void)sel;
    return 0; /* UIImageOrientationUp; EXIF orientation not applied */
}
static void uiimage_dealloc(void *self, void *sel) {
    (void)sel;
    if (uiimage_take_owned(self))
        cg_image_release(((InaUIImageLayout *)self)->cg_image);
}
static const InaHostMethod uiimage_extra_class_methods[] = {
    {"imageWithData:", "@24@0:8@16", (void *)uiimage_with_data},
    {"imageWithData:scale:", "@32@0:8@16d24",
     (void *)uiimage_with_data_scale},
};
static const InaHostMethod uiimage_extra_methods[] = {
    {"initWithData:", "@24@0:8@16", (void *)uiimage_init_data},
    {"initWithData:scale:", "@32@0:8@16d24",
     (void *)uiimage_init_data_scale},
    {"CGImage", "^v16@0:8", (void *)uiimage_cgimage},
    {"size", "{CGSize=dd}16@0:8", (void *)uiimage_size},
    {"scale", "d16@0:8", (void *)uiimage_scale},
    {"imageOrientation", "q16@0:8", (void *)uiimage_orientation},
    {"dealloc", "v16@0:8", (void *)uiimage_dealloc},
};
/* fallback class, used only when uikit.c is not linked */
static InaHostClassDef ina_def_UIImage_fallback = {
    .methods = {(uint32_t)(sizeof(uiimage_extra_methods) /
                           sizeof(uiimage_extra_methods[0])),
                uiimage_extra_methods},
    .class_methods = {(uint32_t)(sizeof(uiimage_extra_class_methods) /
                                 sizeof(uiimage_extra_class_methods[0])),
                      uiimage_extra_class_methods},
    .name = "UIImage", .super_name = "NSObject",
    .instance_size = sizeof(InaUIImageLayout),
};
static void merge_methods(InaHostMethodList *list,
                          const InaHostMethod *extra, long extra_count) {
    InaHostMethod *merged =
        malloc(sizeof(InaHostMethod) * (size_t)(list->count + extra_count));
    if (!merged) return;
    long n = 0;
    for (uint32_t i = 0; i < list->count; i++) merged[n++] = list->methods[i];
    for (long i = 0; i < extra_count; i++) {
        int dup = 0;
        for (long j = 0; j < n; j++)
            if (!strcmp(merged[j].name, extra[i].name)) dup = 1;
        if (!dup) merged[n++] = extra[i];
    }
    list->methods = merged;
    list->count = (uint32_t)n;
}
__attribute__((constructor)) static void register_imageio(void) {
    if (&ina_def_UIImage) {
        merge_methods(&ina_def_UIImage.methods, uiimage_extra_methods,
                      (long)(sizeof(uiimage_extra_methods) /
                             sizeof(uiimage_extra_methods[0])));
        merge_methods(&ina_def_UIImage.class_methods,
                      uiimage_extra_class_methods,
                      (long)(sizeof(uiimage_extra_class_methods) /
                             sizeof(uiimage_extra_class_methods[0])));
    } else {
        ina_register_host_class(&ina_def_UIImage_fallback);
    }
}
static void *uiimage_png_representation(void *image) {
    if (!image || (uintptr_t)*(void **)image < 4096) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)image, "CGImage");
    if (!imp) return NULL;
    InaImageFull *im = imp(image, (void *)"CGImage");
    if (!is_image(im)) return NULL;
    ByteBuf out = {0};
    if (!png_encode(im, &out)) { free(out.buf); return NULL; }
    void *data = ina_nsdata_new(out.buf, (long)out.len);
    free(out.buf);
    return data;
}
static void *uiimage_jpeg_representation(void *image, double quality) {
    (void)image; (void)quality;
    fprintf(stderr, "[ina] UIImageJPEGRepresentation: no JPEG encoder\n");
    return NULL;
}

struct InaSym { const char *name; void *addr; };
#define CLS_SYM(n) {"_OBJC_CLASS_$_" #n, &ina_def_##n.cls}, \
                   {"_OBJC_METACLASS_$_" #n, &ina_def_##n.meta}
const struct InaSym ina_imageio_symbols[] = {
    {"_CGImageGetWidth", (void *)cg_image_width},
    {"_CGImageGetHeight", (void *)cg_image_height},
    {"_CGImageGetBitsPerComponent", (void *)cg_image_bpc},
    {"_CGImageGetBitsPerPixel", (void *)cg_image_bpp},
    {"_CGImageGetBytesPerRow", (void *)cg_image_bpr},
    {"_CGImageGetAlphaInfo", (void *)cg_image_alpha},
    {"_CGImageGetColorSpace", (void *)cg_image_colorspace},
    {"_CGImageRetain", (void *)cg_image_retain},
    {"_CGImageRelease", (void *)cg_image_release},
    {"_CGImageCreateWithImageInRect", (void *)cg_image_in_rect},
    {"_CGImageSourceCreateWithData", (void *)source_create_with_data},
    {"_CGImageSourceGetCount", (void *)source_get_count},
    {"_CGImageSourceGetType", (void *)source_get_type},
    {"_CGImageSourceCreateImageAtIndex", (void *)source_create_image},
    {"_CGImageSourceCopyPropertiesAtIndex",
     (void *)source_copy_properties},
    {"_CGImageSourceRetain", (void *)source_retain},
    {"_CGImageSourceRelease", (void *)source_release},
    {"_CGImageDestinationCreateWithData", (void *)dest_create_with_data},
    {"_CGImageDestinationAddImage", (void *)dest_add_image},
    {"_CGImageDestinationFinalize", (void *)dest_finalize},
    {"_CGImageDestinationRetain", (void *)dest_retain},
    {"_CGImageDestinationRelease", (void *)dest_release},
    {"_UIImagePNGRepresentation", (void *)uiimage_png_representation},
    {"_UIImageJPEGRepresentation", (void *)uiimage_jpeg_representation},
    CLS_SYM(UIImage),
    {"_kUTTypePNG", &kUTTypePNG},
    {"_kUTTypeJPEG", &kUTTypeJPEG},
    {"_kUTTypeImage", &kUTTypeImage},
    {"_kCGImagePropertyPixelWidth", &kCGImagePropertyPixelWidth},
    {"_kCGImagePropertyPixelHeight", &kCGImagePropertyPixelHeight},
    {"_kCGImagePropertyOrientation", &kCGImagePropertyOrientation},
    {"_kCGImagePropertyColorModel", &kCGImagePropertyColorModel},
    {"_kCGImagePropertyDepth", &kCGImagePropertyDepth},
    {"_kCGImagePropertyHasAlpha", &kCGImagePropertyHasAlpha},
    {"_kCGImageSourceTypeIdentifierHint",
     &kCGImageSourceTypeIdentifierHint},
    {NULL, NULL},
};
const int ina_imageio_symbol_count =
    (int)(sizeof(ina_imageio_symbols) / sizeof(ina_imageio_symbols[0])) - 1;
const int ina_imageio_count =
    (int)(sizeof(ina_imageio_symbols) / sizeof(ina_imageio_symbols[0])) - 1;
