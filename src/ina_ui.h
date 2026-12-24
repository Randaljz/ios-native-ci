/* Shared layouts for the clean-room UI wave. Guest headers mirror these
   structs so guest subclasses get correct ivar offsets. No Apple code. */
#ifndef INA_UI_H
#define INA_UI_H
#include "ina_internal.h"

typedef struct { double x, y; } InaPoint;
typedef struct { double width, height; } InaSize;
typedef struct { InaPoint origin; InaSize size; } InaRect;

typedef struct { double r, g, b, a; } InaRGBA;
typedef struct InaCGColor { InaRGBA c; long refcount; } InaCGColor;
typedef struct InaCGContext {
    unsigned char *pixels; int width, height; InaRGBA fill;
    double tx, ty;
} InaCGContext;

/* Decoded bitmap shared with ImageIO (produced there, drawn by UIKit).
   pixels is RGBA8, row-major, width*height*4 bytes, no row padding.
   Ownership stays with the producer; UIImage does not free it. */
typedef struct InaCGImage {
    int width;
    int height;
    unsigned char *pixels; /* RGBA */
} InaCGImage;

/* NSLayoutAttribute values (public API numbering) */
enum {
    INA_LAYOUT_NOT_AN_ATTRIBUTE = 0,
    INA_LAYOUT_LEFT = 1, INA_LAYOUT_RIGHT = 2,
    INA_LAYOUT_TOP = 3, INA_LAYOUT_BOTTOM = 4,
    INA_LAYOUT_LEADING = 5, INA_LAYOUT_TRAILING = 6,
    INA_LAYOUT_WIDTH = 7, INA_LAYOUT_HEIGHT = 8,
    INA_LAYOUT_CENTER_X = 9, INA_LAYOUT_CENTER_Y = 10,
    INA_LAYOUT_LAST_BASELINE = 11, INA_LAYOUT_FIRST_BASELINE = 12,
    INA_LAYOUT_LEFT_MARGIN = 13, INA_LAYOUT_RIGHT_MARGIN = 14,
    INA_LAYOUT_TOP_MARGIN = 15, INA_LAYOUT_BOTTOM_MARGIN = 16,
    INA_LAYOUT_LEADING_MARGIN = 17, INA_LAYOUT_TRAILING_MARGIN = 18
};
/* NSLayoutRelation values */
enum {
    INA_LAYOUT_LESS_THAN_OR_EQUAL = -1,
    INA_LAYOUT_EQUAL = 0,
    INA_LAYOUT_GREATER_THAN_OR_EQUAL = 1
};
/* UIViewContentMode values */
enum {
    INA_CONTENT_SCALE_TO_FILL = 0, INA_CONTENT_SCALE_ASPECT_FIT = 1,
    INA_CONTENT_SCALE_ASPECT_FILL = 2, INA_CONTENT_REDRAW = 3,
    INA_CONTENT_CENTER = 4, INA_CONTENT_TOP = 5, INA_CONTENT_BOTTOM = 6,
    INA_CONTENT_LEFT = 7, INA_CONTENT_RIGHT = 8, INA_CONTENT_TOP_LEFT = 9,
    INA_CONTENT_TOP_RIGHT = 10, INA_CONTENT_BOTTOM_LEFT = 11,
    INA_CONTENT_BOTTOM_RIGHT = 12
};

/* framebuffer / PNG (render.c) */
InaCGContext *ina_fb_create(int w, int h);
void ina_fb_fill_rect(InaCGContext *ctx, InaRect r, InaRGBA c);
void ina_fb_fill_rounded(InaCGContext *ctx, InaRect r, double radius, InaRGBA c);
void ina_fb_draw_text(InaCGContext *ctx, const char *utf8, double x, double y,
                      double font_size, InaRGBA c, int bold);
double ina_text_width(const char *utf8, double font_size);
int ina_fb_write_png(InaCGContext *ctx, const char *path);
void ina_fb_free(InaCGContext *ctx);

/* object layouts (isa first, matching guest declarations) */
typedef struct InaUIView InaUIView;
struct InaUIView {
    void *isa;
    InaRect frame;
    InaRect bounds;
    void *superview;
    void **subviews; long sub_count, sub_cap;
    void *background_color; /* UIColor* or nil */
    void *layer;            /* CALayer* */
    double alpha;
    long tag;
    int hidden;
    int user_interaction;
    int clips_to_bounds;
    /* appended after the original layout: old guest ivar offsets and
       old guest subclasses (smaller instance_start) stay valid; host
       code guards these fields by instance_start before touching them */
    long content_mode;              /* INA_CONTENT_* */
    int translates_autoresizing;    /* default YES */
    int ina_layout_init;            /* common-init ran once */
    void *anchors[8];               /* leading,trailing,top,bottom,
                                       width,height,centerX,centerY */
};
typedef struct {
    InaUIView view;
    void *text;       /* NSString* */
    void *font;       /* UIFont* */
    void *text_color; /* UIColor* */
    long alignment;
    long number_of_lines;
} InaUILabel;
typedef struct {
    InaUIView view;
    void *target;
    const char *action; /* SEL */
    unsigned long events;
} InaUIControl;
typedef struct {
    InaUIControl control;
    void *title;       /* NSString* */
    void *title_color; /* UIColor* */
    void *title_font;  /* UIFont* */
} InaUIButton;
typedef struct {
    void *isa;
    void *view;  /* UIView* */
    void *title; /* NSString* */
    void *parent;
} InaUIViewController;
typedef struct {
    InaUIView view;
    void *root_vc;
    int is_key;
} InaUIWindow;
typedef struct {
    void *isa;
    void *delegate;
    void *key_window;
} InaUIApplication;
typedef struct {
    InaUIView view;
    InaSize content_size;
    InaPoint content_offset; /* mirrored into view.bounds.origin */
    int scroll_enabled;
    int bounces;
} InaUIScrollView;
typedef struct {
    void *isa;
    void *cg_image; /* InaCGImage*, not owned */
    double scale;
} InaUIImage;
typedef struct {
    InaUIView view;
    void *image; /* UIImage* */
} InaUIImageView;
typedef struct {
    InaUIViewController vc;
    void **stack; long stack_count, stack_cap; /* UIViewController* */
    int navigation_bar_hidden; /* stored only; no bar is rendered */
} InaUINavigationController;
typedef struct {
    void *isa;
    void *first_item;       /* UIView* */
    long first_attribute;   /* INA_LAYOUT_* */
    long relation;          /* INA_LAYOUT_*_OR_EQUAL / EQUAL */
    void *second_item;      /* UIView* or nil */
    long second_attribute;
    double multiplier;
    double constant;
    int active;
    void *owner;            /* view it was added to, or nil */
    double priority;        /* 1000 = required; solver order only */
} InaNSLayoutConstraint;
typedef struct {
    void *isa;
    void *view;             /* UIView* */
    long attribute;         /* INA_LAYOUT_* */
} InaNSLayoutAnchor;
/* Touch objects (src/touch_classes.c). Window points, origin
   top-left; locationInView: converts against absolute frames. */
typedef struct {
    void *isa;
    long phase;             /* INA_TOUCH_PHASE_* (ina_touch.h) */
    InaPoint window_point;
    InaPoint previous_window_point;
    void *view;             /* hit view captured at began */
    void *window;
    double timestamp;       /* monotonic seconds */
    long tap_count;
    long type;              /* UITouchTypeDirect = 0 */
    double force;           /* 0 = unknown */
    long pointer_id;        /* host contact id */
} InaUITouch;
typedef struct {
    void *isa;
    long type;              /* UIEventTypeTouches = 0 */
    long subtype;
    double timestamp;
    void *touches;          /* InaNSSet of InaUITouch */
} InaUIEvent;
/* layout of the existing NSSet class (src/dataweb.c) */
typedef struct {
    void *isa;
    void **items;
    long count, cap;
} InaNSSet;
typedef struct { void *isa; double r, g, b, a; } InaUIColor;
typedef struct { void *isa; double size; int bold; const char *name; } InaUIFont;
typedef struct { void *isa; InaRect bounds; double scale; } InaUIScreen;
typedef struct InaCALayer InaCALayer;
struct InaCALayer {
    void *isa;
    InaRect frame;
    InaRect bounds;
    InaPoint position;
    void *background_color; /* CGColorRef */
    double corner_radius;
    double opacity;
    void **sublayers; long sub_count, sub_cap;
    void *superlayer;
    void *contents;
};

/* helpers shared across UI files */
void *ina_msg0(void *obj, const char *sel);
void *ina_msg1(void *obj, const char *sel, void *arg);
int ina_responds(void *obj, const char *sel);
InaRect ina_view_absolute_frame(void *view); /* incl. scroll offsets */
void ina_layout_if_needed(void *view); /* solve constraints + layoutSubviews */
void ina_render_window(void *window, const char *png_path);
/* touch dispatch API lives in ina_touch.h (ina_dispatch_touch et al.) */
void ina_touch_register_classes(void); /* UITouch/UIEvent */
void *ina_touch_object_new(long phase, InaPoint point, InaPoint previous,
                           void *view, void *window, double timestamp,
                           long tap_count, double force, long pointer_id);
void *ina_event_object_new(void *touch); /* UIEvent wrapping one touch */
void ina_dispatch_drain_main(void);

#endif
