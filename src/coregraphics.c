/* Clean-room CoreGraphics geometry subset: points, sizes, rects and the
   pure-math helpers applications call constantly. Public API surface,
   our implementation. Rendering (CGContext) is a later wave. */
#include <math.h>
#include <stddef.h>

typedef struct { double x, y; } InaPoint;
typedef struct { double width, height; } InaSize;
typedef struct { InaPoint origin; InaSize size; } InaRect;

static InaPoint cg_point_make(double x, double y) { InaPoint p = {x, y}; return p; }
static InaSize cg_size_make(double w, double h) { InaSize s = {w, h}; return s; }
static InaRect cg_rect_make(double x, double y, double w, double h) {
    InaRect r = {{x, y}, {w, h}}; return r;
}
static double cg_rect_min_x(InaRect r) { return r.origin.x; }
static double cg_rect_min_y(InaRect r) { return r.origin.y; }
static double cg_rect_max_x(InaRect r) { return r.origin.x + r.size.width; }
static double cg_rect_max_y(InaRect r) { return r.origin.y + r.size.height; }
static double cg_rect_mid_x(InaRect r) { return r.origin.x + r.size.width / 2; }
static double cg_rect_mid_y(InaRect r) { return r.origin.y + r.size.height / 2; }
static double cg_rect_width(InaRect r) { return fabs(r.size.width); }
static double cg_rect_height(InaRect r) { return fabs(r.size.height); }
static int cg_rect_is_empty(InaRect r) { return r.size.width <= 0 || r.size.height <= 0; }
static int cg_rect_contains_point(InaRect r, InaPoint p) {
    return p.x >= r.origin.x && p.x < r.origin.x + r.size.width &&
           p.y >= r.origin.y && p.y < r.origin.y + r.size.height;
}
static int cg_rect_intersects(InaRect a, InaRect b) {
    return a.origin.x < b.origin.x + b.size.width &&
           b.origin.x < a.origin.x + a.size.width &&
           a.origin.y < b.origin.y + b.size.height &&
           b.origin.y < a.origin.y + a.size.height;
}
static InaRect cg_rect_intersection(InaRect a, InaRect b) {
    double x = fmax(a.origin.x, b.origin.x);
    double y = fmax(a.origin.y, b.origin.y);
    double mx = fmin(a.origin.x + a.size.width, b.origin.x + b.size.width);
    double my = fmin(a.origin.y + a.size.height, b.origin.y + b.size.height);
    if (mx <= x || my <= y) return cg_rect_make(0, 0, 0, 0);
    return cg_rect_make(x, y, mx - x, my - y);
}
static InaRect cg_rect_union(InaRect a, InaRect b) {
    double x = fmin(a.origin.x, b.origin.x);
    double y = fmin(a.origin.y, b.origin.y);
    double mx = fmax(a.origin.x + a.size.width, b.origin.x + b.size.width);
    double my = fmax(a.origin.y + a.size.height, b.origin.y + b.size.height);
    return cg_rect_make(x, y, mx - x, my - y);
}
static InaRect cg_rect_inset(InaRect r, double dx, double dy) {
    return cg_rect_make(r.origin.x + dx, r.origin.y + dy,
                        r.size.width - 2 * dx, r.size.height - 2 * dy);
}
static InaRect cg_rect_offset(InaRect r, double dx, double dy) {
    return cg_rect_make(r.origin.x + dx, r.origin.y + dy,
                        r.size.width, r.size.height);
}
static int cg_point_equal(InaPoint a, InaPoint b) { return a.x == b.x && a.y == b.y; }
static int cg_size_equal(InaSize a, InaSize b) {
    return a.width == b.width && a.height == b.height;
}
static int cg_rect_equal(InaRect a, InaRect b) {
    return cg_point_equal(a.origin, b.origin) && cg_size_equal(a.size, b.size);
}

struct InaSym { const char *name; void *addr; };
const struct InaSym ina_cg_symbols[] = {
    {"_CGPointMake", (void *)cg_point_make},
    {"_CGSizeMake", (void *)cg_size_make},
    {"_CGRectMake", (void *)cg_rect_make},
    {"_CGRectGetMinX", (void *)cg_rect_min_x},
    {"_CGRectGetMinY", (void *)cg_rect_min_y},
    {"_CGRectGetMaxX", (void *)cg_rect_max_x},
    {"_CGRectGetMaxY", (void *)cg_rect_max_y},
    {"_CGRectGetMidX", (void *)cg_rect_mid_x},
    {"_CGRectGetMidY", (void *)cg_rect_mid_y},
    {"_CGRectGetWidth", (void *)cg_rect_width},
    {"_CGRectGetHeight", (void *)cg_rect_height},
    {"_CGRectIsEmpty", (void *)cg_rect_is_empty},
    {"_CGRectContainsPoint", (void *)cg_rect_contains_point},
    {"_CGRectIntersectsRect", (void *)cg_rect_intersects},
    {"_CGRectIntersection", (void *)cg_rect_intersection},
    {"_CGRectUnion", (void *)cg_rect_union},
    {"_CGRectInset", (void *)cg_rect_inset},
    {"_CGRectOffset", (void *)cg_rect_offset},
    {"_CGPointEqualToPoint", (void *)cg_point_equal},
    {"_CGSizeEqualToSize", (void *)cg_size_equal},
    {"_CGRectEqualToRect", (void *)cg_rect_equal},
    {NULL, NULL},
};
const int ina_cg_symbol_count =
    (int)(sizeof(ina_cg_symbols) / sizeof(ina_cg_symbols[0])) - 1;
