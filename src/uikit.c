/* Clean-room UIKit core subset: UIApplication, UIWindow, UIView,
   UILabel, UIButton/UIControl, UIViewController, UIColor, UIFont,
   UIScreen, UIResponder, plus basic Auto Layout (NSLayoutConstraint/
   NSLayoutAnchor with an iterative solver), UIScrollView,
   UINavigationController and UIImage/UIImageView over InaCGImage.
   Renders the view tree to a PNG framebuffer and simulates taps for
   CI. Public API surface, our implementation. No Apple code. */
#define _GNU_SOURCE
#include "ina_touch.h"
#include <math.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern InaHostClassDef ina_def_UIResponder, ina_def_UIView, ina_def_UILabel,
    ina_def_UIControl, ina_def_UIButton, ina_def_UIViewController,
    ina_def_UIWindow, ina_def_UIApplication, ina_def_UIColor,
    ina_def_UIFont, ina_def_UIScreen, ina_def_CALayer,
    ina_def_UIScrollView, ina_def_UIImage, ina_def_UIImageView,
    ina_def_UINavigationController, ina_def_NSLayoutConstraint,
    ina_def_NSLayoutAnchor, ina_def_NSLayoutXAxisAnchor,
    ina_def_NSLayoutYAxisAnchor, ina_def_NSLayoutDimension,
    ina_def_UITouch, ina_def_UIEvent;

/* defined below; used by UIView/render paths above their sections */
static void *view_anchor(void *view, long index);
static void view_add_constraint(void *view, void *constraint);
static void view_remove_constraint(void *view, void *constraint);
static void *view_constraints(void *view);
static void constraint_set_active(void *constraint, int active);
static void sync_navigation_controllers(void);
static void view_set_frame(void *self, void *sel, InaRect f);

void *ina_msg0(void *obj, const char *sel) {
    if (!obj) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    return imp ? imp(obj, (void *)sel) : NULL;
}
void *ina_msg1(void *obj, const char *sel, void *arg) {
    if (!obj) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    return imp ? ((void *(*)(void *, void *, void *))imp)(obj, (void *)sel, arg) : NULL;
}
int ina_responds(void *obj, const char *sel) {
    return obj && ina_lookup_imp(*(void **)obj, sel) != NULL;
}
static void retain_obj(void *o) { if (o) ina_set_refcount(o, ina_refcount(o) + 1); }

static int is_view(void *obj) {
    return obj && ina_is_kind_of(obj, &ina_def_UIView.cls);
}
static int is_scroll_view(void *obj) {
    return obj && ina_is_kind_of(obj, &ina_def_UIScrollView.cls);
}
/* The fields appended to InaUIView (content_mode .. anchors) only exist
   in host allocations and in guest subclasses compiled against the new
   header. A guest subclass built against the old header has a smaller
   instance_start (its ivars begin where our new fields now sit), so
   check that before touching the tail; old guests keep working with
   defaults instead of corrupted ivars. */
static int view_has_layout_fields(void *view) {
    if (!view) return 0;
    if (ina_instance_size(*(InaClass **)view) < sizeof(InaUIView)) return 0;
    for (InaClass *cls = *(InaClass **)view; cls; cls = cls->superclass) {
        const InaClassRO *ro =
            (const InaClassRO *)((uintptr_t)cls->data & ~(uintptr_t)7);
        if (!ro || (ro->flags & INA_RO_HOST)) return 1; /* host class */
        InaClass *super = cls->superclass;
        if (!super) return 0;
        const InaClassRO *super_ro =
            (const InaClassRO *)((uintptr_t)super->data & ~(uintptr_t)7);
        if (super_ro && (super_ro->flags & INA_RO_HOST))
            return ro->instance_start >= ina_instance_size(super);
        /* guest-on-guest: keep walking to the first guest class */
    }
    return 0;
}
static long array_count(void *array) {
    return array ? (long)(uintptr_t)ina_msg0(array, "count") : 0;
}
static void *array_at(void *array, long index) {
    return ina_msg1(array, "objectAtIndex:", (void *)(uintptr_t)index);
}

/* ---------- UIColor / UIFont / UIScreen ---------- */
static void *color_rgba(InaClass *cls, void *sel, double r, double g, double b, double a) {
    (void)sel;
    InaUIColor *c = ina_alloc_object(cls);
    c->r = r; c->g = g; c->b = b; c->a = a;
    return c;
}
static void *color_white(InaClass *cls, void *sel) {
    return color_rgba(cls, sel, 1, 1, 1, 1);
}
static void *color_black(InaClass *cls, void *sel) {
    return color_rgba(cls, sel, 0, 0, 0, 1);
}
static void *color_clear(InaClass *cls, void *sel) {
    return color_rgba(cls, sel, 0, 0, 0, 0);
}
static void *color_system_blue(InaClass *cls, void *sel) {
    return color_rgba(cls, sel, 0.0, 0.48, 1.0, 1);
}
static void *color_system_background(InaClass *cls, void *sel) {
    return color_rgba(cls, sel, 1, 1, 1, 1);
}
static void *color_label(InaClass *cls, void *sel) {
    return color_rgba(cls, sel, 0, 0, 0, 1);
}
static int color_get_rgba(void *self, void *sel, double *r, double *g, double *b, double *a) {
    (void)sel;
    InaUIColor *c = self;
    if (r) *r = c->r;
    if (g) *g = c->g;
    if (b) *b = c->b;
    if (a) *a = c->a;
    return 1;
}
static const InaHostMethod uicolor_class_methods[] = {
    {"colorWithRed:green:blue:alpha:", "@48@0:8d16d24d32d40", (void *)color_rgba},
    {"whiteColor", "@16@0:8", (void *)color_white},
    {"blackColor", "@16@0:8", (void *)color_black},
    {"clearColor", "@16@0:8", (void *)color_clear},
    {"systemBlueColor", "@16@0:8", (void *)color_system_blue},
    {"systemBackgroundColor", "@16@0:8", (void *)color_system_background},
    {"labelColor", "@16@0:8", (void *)color_label},
};
static const InaHostMethod uicolor_methods[] = {
    {"getRed:green:blue:alpha:", "B48@0:8^d16^d24^d32^d40", (void *)color_get_rgba},
};
InaHostClassDef ina_def_UIColor = {
    .methods = {1, uicolor_methods},
    .class_methods = {7, uicolor_class_methods},
    .name = "UIColor", .super_name = "NSObject", .instance_size = sizeof(InaUIColor),
};

static void *font_system(InaClass *cls, void *sel, double size) {
    (void)sel;
    InaUIFont *f = ina_alloc_object(cls);
    f->size = size; f->bold = 0; f->name = "System";
    return f;
}
static void *font_bold(InaClass *cls, void *sel, double size) {
    InaUIFont *f = font_system(cls, sel, size);
    f->bold = 1; f->name = "System-Bold";
    return f;
}
static void *font_named(InaClass *cls, void *sel, void *name, double size) {
    (void)sel;
    InaUIFont *f = ina_alloc_object(cls);
    f->size = size;
    f->name = ina_nsstring_utf8(name);
    f->bold = strstr(f->name, "Bold") != NULL;
    return f;
}
static double font_point_size(void *self, void *sel) {
    (void)sel; return ((InaUIFont *)self)->size;
}
static void *font_name(void *self, void *sel) {
    (void)sel; return ina_nsstring_new(((InaUIFont *)self)->name, -1);
}
static const InaHostMethod uifont_class_methods[] = {
    {"systemFontOfSize:", "@24@0:8d16", (void *)font_system},
    {"boldSystemFontOfSize:", "@24@0:8d16", (void *)font_bold},
    {"fontWithName:size:", "@32@0:8@16d24", (void *)font_named},
};
static const InaHostMethod uifont_methods[] = {
    {"pointSize", "d16@0:8", (void *)font_point_size},
    {"fontName", "@16@0:8", (void *)font_name},
};
InaHostClassDef ina_def_UIFont = {
    .methods = {2, uifont_methods},
    .class_methods = {3, uifont_class_methods},
    .name = "UIFont", .super_name = "NSObject", .instance_size = sizeof(InaUIFont),
};

static void *screen_main(InaClass *cls, void *sel) {
    (void)sel;
    static void *screen;
    if (!screen) {
        InaUIScreen *s = ina_alloc_object(cls);
        s->bounds = (InaRect){{0, 0}, {440, 956}}; /* iPhone 18 Pro Max points */
        s->scale = 3;
        screen = s;
    }
    return screen;
}
static InaRect screen_bounds(void *self, void *sel) {
    (void)sel; return ((InaUIScreen *)self)->bounds;
}
static double screen_scale(void *self, void *sel) {
    (void)sel; return ((InaUIScreen *)self)->scale;
}
static const InaHostMethod uiscreen_class_methods[] = {
    {"mainScreen", "@16@0:8", (void *)screen_main},
};
static const InaHostMethod uiscreen_methods[] = {
    {"bounds", "{CGRect={CGPoint=dd}{CGSize=dd}}16@0:8", (void *)screen_bounds},
    {"scale", "d16@0:8", (void *)screen_scale},
};
InaHostClassDef ina_def_UIScreen = {
    .methods = {2, uiscreen_methods},
    .class_methods = {1, uiscreen_class_methods},
    .name = "UIScreen", .super_name = "NSObject", .instance_size = sizeof(InaUIScreen),
};

/* ---------- UIResponder / UIView ---------- */
static void responder_noop(void *self, void *sel) { (void)self; (void)sel; }
static const InaHostMethod uiresponder_methods[] = {
    {"touchesBegan:withEvent:", "v32@0:8@16@24", (void *)responder_noop},
    {"touchesMoved:withEvent:", "v32@0:8@16@24", (void *)responder_noop},
    {"touchesEnded:withEvent:", "v32@0:8@16@24", (void *)responder_noop},
    {"touchesCancelled:withEvent:", "v32@0:8@16@24", (void *)responder_noop},
    {"becomeFirstResponder", "B16@0:8", (void *)responder_noop},
    {"resignFirstResponder", "B16@0:8", (void *)responder_noop},
};
InaHostClassDef ina_def_UIResponder = {
    .methods = {6, uiresponder_methods},
    .class_methods = {0, NULL},
    .name = "UIResponder", .super_name = "NSObject", .instance_size = sizeof(void *),
};

static void view_common_init(InaUIView *v) {
    /* Defaults are applied once: re-running this on addSubview used to
       reset alpha/userInteraction the caller had already set (and would
       reset translatesAutoresizingMaskIntoConstraints). Old-layout
       guest subclasses have no init flag, so they keep the old
       always-reset behaviour for the original fields only. */
    if (!view_has_layout_fields(v) || !v->ina_layout_init) {
        v->alpha = 1;
        v->user_interaction = 1;
        if (view_has_layout_fields(v)) {
            v->ina_layout_init = 1;
            v->translates_autoresizing = 1; /* UIKit default */
            if (is_scroll_view(v)) {
                InaUIScrollView *sv = (InaUIScrollView *)v;
                sv->scroll_enabled = 1;
                sv->bounces = 1;
                v->clips_to_bounds = 1;
            }
            if (ina_is_kind_of(v, &ina_def_UIImageView.cls))
                v->user_interaction = 0;
        }
    }
    if (!v->layer) {
        v->layer = ina_alloc_object(&ina_def_CALayer.cls);
        ((InaCALayer *)v->layer)->opacity = 1;
    }
}
static void *view_init_with_frame(void *self, void *sel, InaRect frame) {
    (void)sel;
    InaUIView *v = self;
    view_common_init(v);
    v->frame = frame;
    v->bounds = (InaRect){{0, 0}, frame.size};
    if (v->layer) ((InaCALayer *)v->layer)->frame = frame;
    return self;
}
static void *view_init(void *self, void *sel) {
    return view_init_with_frame(self, sel, (InaRect){{0, 0}, {0, 0}});
}
static InaRect view_frame(void *self, void *sel) { (void)sel; return ((InaUIView *)self)->frame; }
static void view_set_frame(void *self, void *sel, InaRect f) {
    (void)sel;
    InaUIView *v = self;
    v->frame = f;
    v->bounds.size = f.size;
    if (v->layer) ((InaCALayer *)v->layer)->frame = f;
    /* if this is a navigation controller's view, its top view follows */
    sync_navigation_controllers();
}
static InaRect view_bounds(void *self, void *sel) { (void)sel; return ((InaUIView *)self)->bounds; }
static void view_set_bounds(void *self, void *sel, InaRect b) {
    (void)sel; ((InaUIView *)self)->bounds = b;
}
static InaPoint view_center(void *self, void *sel) {
    (void)sel;
    InaUIView *v = self;
    return (InaPoint){v->frame.origin.x + v->frame.size.width / 2,
                      v->frame.origin.y + v->frame.size.height / 2};
}
static void view_set_center(void *self, void *sel, InaPoint c) {
    (void)sel;
    InaUIView *v = self;
    v->frame.origin.x = c.x - v->frame.size.width / 2;
    v->frame.origin.y = c.y - v->frame.size.height / 2;
}
static void *view_bg(void *self, void *sel) { (void)sel; return ((InaUIView *)self)->background_color; }
static void view_set_bg(void *self, void *sel, void *color) {
    (void)sel;
    retain_obj(color);
    ((InaUIView *)self)->background_color = color;
}
static void *view_layer(void *self, void *sel) {
    (void)sel;
    InaUIView *v = self;
    view_common_init(v);
    return v->layer;
}
static double view_alpha(void *self, void *sel) { (void)sel; return ((InaUIView *)self)->alpha; }
static void view_set_alpha(void *self, void *sel, double a) {
    (void)sel; ((InaUIView *)self)->alpha = a;
}
static int view_hidden(void *self, void *sel) { (void)sel; return ((InaUIView *)self)->hidden; }
static void view_set_hidden(void *self, void *sel, int h) {
    (void)sel; ((InaUIView *)self)->hidden = h;
}
static long view_tag(void *self, void *sel) { (void)sel; return ((InaUIView *)self)->tag; }
static void view_set_tag(void *self, void *sel, long t) {
    (void)sel; ((InaUIView *)self)->tag = t;
}
static int view_user_interaction(void *self, void *sel) {
    (void)sel; return ((InaUIView *)self)->user_interaction;
}
static void view_set_user_interaction(void *self, void *sel, int on) {
    (void)sel; ((InaUIView *)self)->user_interaction = on;
}
static void view_add_subview(void *self, void *sel, void *sub) {
    (void)sel;
    if (!sub) return;
    InaUIView *v = self, *s = sub;
    view_common_init(v);
    view_common_init(s);
    if (v->sub_count == v->sub_cap) {
        v->sub_cap = v->sub_cap ? v->sub_cap * 2 : 4;
        v->subviews = realloc(v->subviews, sizeof(void *) * (size_t)v->sub_cap);
    }
    retain_obj(sub);
    v->subviews[v->sub_count++] = sub;
    s->superview = self;
    if (v->layer && s->layer) {
        InaCALayer *parent = v->layer;
        if (parent->sub_count == parent->sub_cap) {
            parent->sub_cap = parent->sub_cap ? parent->sub_cap * 2 : 4;
            parent->sublayers = realloc(parent->sublayers,
                                        sizeof(void *) * (size_t)parent->sub_cap);
        }
        parent->sublayers[parent->sub_count++] = s->layer;
        ((InaCALayer *)s->layer)->superlayer = parent;
    }
}
static void view_remove_from_superview(void *self, void *sel) {
    (void)sel;
    InaUIView *v = self, *parent = v->superview;
    if (parent) {
        for (long i = 0; i < parent->sub_count; i++)
            if (parent->subviews[i] == self) {
                memmove(&parent->subviews[i], &parent->subviews[i + 1],
                        sizeof(void *) * (size_t)(parent->sub_count - i - 1));
                parent->sub_count--;
                break;
            }
    }
    v->superview = NULL;
}
static void *view_subviews(void *self, void *sel) {
    (void)sel;
    InaUIView *v = self;
    return ina_nsarray_new(v->subviews, v->sub_count);
}
static void *view_superview(void *self, void *sel) {
    (void)sel; return ((InaUIView *)self)->superview;
}
static void *view_window(void *self, void *sel) {
    (void)sel;
    InaUIView *v = self;
    while (v->superview) v = v->superview;
    return ina_is_kind_of(v, &ina_def_UIWindow.cls) ? v : NULL;
}
/* point is in the receiver's coordinate system, whose origin sits at
   bounds.origin (nonzero for a scrolled UIScrollView). Children are
   tested front-to-back (last added first). Hidden, nearly transparent
   and interaction-disabled subtrees are skipped entirely, so a
   UILabel/UIImageView (interaction off by default) lets touches fall
   through to whatever is beneath it. A child partly outside its
   parent is only hittable where the parent itself is: the parent
   check runs first, as in UIKit. */
static int view_point_inside(void *self, void *sel, InaPoint point,
                             void *event) {
    (void)sel; (void)event;
    InaUIView *v = self;
    return ina_rect_contains_point(v->bounds, point);
}
static void *view_hit_test(void *self, void *sel, InaPoint point, void *event) {
    (void)sel; (void)event;
    InaUIView *v = self;
    if (v->hidden || v->alpha < 0.01 || !v->user_interaction) return NULL;
    if (!ina_rect_contains_point(v->bounds, point)) return NULL;
    for (long i = v->sub_count - 1; i >= 0; i--) {
        InaUIView *sub = v->subviews[i];
        /* receiver coords -> child coords: subtract the child's frame
           origin, then shift by the child's own bounds origin (its
           scroll offset). This replaces the old scroll-parent special
           case and is equivalent for UIScrollView, whose bounds.origin
           mirrors contentOffset. */
        InaPoint local = {point.x - sub->frame.origin.x +
                              sub->bounds.origin.x,
                          point.y - sub->frame.origin.y +
                              sub->bounds.origin.y};
        void *hit = view_hit_test(sub, sel, local, event);
        if (hit) return hit;
    }
    return self;
}
/* A view-local point p sits at window point p + abs.origin -
   bounds.origin (bounds.origin is the scroll offset); invert for the
   other direction. nil view means window coordinates. */
static InaPoint view_to_window(void *view, InaPoint point) {
    InaRect abs = ina_view_absolute_frame(view);
    InaUIView *v = view;
    return (InaPoint){point.x + abs.origin.x - v->bounds.origin.x,
                      point.y + abs.origin.y - v->bounds.origin.y};
}
static InaPoint window_to_view(void *view, InaPoint window_point) {
    InaRect abs = ina_view_absolute_frame(view);
    InaUIView *v = view;
    return (InaPoint){window_point.x - abs.origin.x + v->bounds.origin.x,
                      window_point.y - abs.origin.y + v->bounds.origin.y};
}
static InaPoint view_convert_to(void *self, void *sel, InaPoint point,
                                void *to_view) {
    (void)sel;
    InaPoint window_point = view_to_window(self, point);
    return to_view ? window_to_view(to_view, window_point) : window_point;
}
static InaPoint view_convert_from(void *self, void *sel, InaPoint point,
                                  void *from_view) {
    (void)sel;
    InaPoint window_point =
        from_view ? view_to_window(from_view, point) : point;
    return window_to_view(self, window_point);
}
static void view_noop(void *self, void *sel) { (void)self; (void)sel; }
static void view_set_clips(void *self, void *sel, int on) {
    (void)sel; ((InaUIView *)self)->clips_to_bounds = on;
}
static int view_clips(void *self, void *sel) {
    (void)sel; return ((InaUIView *)self)->clips_to_bounds;
}
static long view_content_mode(void *self, void *sel) {
    (void)sel;
    return view_has_layout_fields(self)
        ? ((InaUIView *)self)->content_mode : INA_CONTENT_SCALE_TO_FILL;
}
static void view_set_content_mode(void *self, void *sel, long mode) {
    (void)sel;
    if (view_has_layout_fields(self))
        ((InaUIView *)self)->content_mode = mode;
}
static int view_translates(void *self, void *sel) {
    (void)sel;
    if (!view_has_layout_fields(self)) return 1;
    InaUIView *v = self;
    return v->ina_layout_init ? v->translates_autoresizing : 1;
}
static void view_set_translates(void *self, void *sel, int flag) {
    (void)sel;
    if (!view_has_layout_fields(self)) return;
    InaUIView *v = self;
    view_common_init(v); /* settle defaults before overriding one */
    v->translates_autoresizing = flag;
}
static void view_add_constraint_m(void *self, void *sel, void *constraint) {
    (void)sel; view_add_constraint(self, constraint);
}
static void view_add_constraints_m(void *self, void *sel, void *constraints) {
    (void)sel;
    for (long i = 0, n = array_count(constraints); i < n; i++)
        view_add_constraint(self, array_at(constraints, i));
}
static void view_remove_constraint_m(void *self, void *sel, void *constraint) {
    (void)sel; view_remove_constraint(self, constraint);
}
static void *view_constraints_m(void *self, void *sel) {
    (void)sel; return view_constraints(self);
}
static void *view_leading_anchor(void *self, void *sel) {
    (void)sel; return view_anchor(self, 0);
}
static void *view_trailing_anchor(void *self, void *sel) {
    (void)sel; return view_anchor(self, 1);
}
static void *view_top_anchor(void *self, void *sel) {
    (void)sel; return view_anchor(self, 2);
}
static void *view_bottom_anchor(void *self, void *sel) {
    (void)sel; return view_anchor(self, 3);
}
static void *view_width_anchor(void *self, void *sel) {
    (void)sel; return view_anchor(self, 4);
}
static void *view_height_anchor(void *self, void *sel) {
    (void)sel; return view_anchor(self, 5);
}
static void *view_center_x_anchor(void *self, void *sel) {
    (void)sel; return view_anchor(self, 6);
}
static void *view_center_y_anchor(void *self, void *sel) {
    (void)sel; return view_anchor(self, 7);
}
static void view_layout_if_needed(void *self, void *sel) {
    (void)sel; ina_layout_if_needed(self);
}

static const InaHostMethod uiview_methods[] = {
    {"initWithFrame:", "@48@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16", (void *)view_init_with_frame},
    {"init", "@16@0:8", (void *)view_init},
    {"frame", "{CGRect={CGPoint=dd}{CGSize=dd}}16@0:8", (void *)view_frame},
    {"setFrame:", "v48@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16", (void *)view_set_frame},
    {"bounds", "{CGRect={CGPoint=dd}{CGSize=dd}}16@0:8", (void *)view_bounds},
    {"setBounds:", "v48@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16", (void *)view_set_bounds},
    {"center", "{CGPoint=dd}16@0:8", (void *)view_center},
    {"setCenter:", "v32@0:8{CGPoint=dd}16", (void *)view_set_center},
    {"backgroundColor", "@16@0:8", (void *)view_bg},
    {"setBackgroundColor:", "v24@0:8@16", (void *)view_set_bg},
    {"layer", "@16@0:8", (void *)view_layer},
    {"alpha", "d16@0:8", (void *)view_alpha},
    {"setAlpha:", "v24@0:8d16", (void *)view_set_alpha},
    {"isHidden", "B16@0:8", (void *)view_hidden},
    {"hidden", "B16@0:8", (void *)view_hidden},
    {"setHidden:", "v20@0:8B16", (void *)view_set_hidden},
    {"tag", "q16@0:8", (void *)view_tag},
    {"setTag:", "v24@0:8q16", (void *)view_set_tag},
    {"isUserInteractionEnabled", "B16@0:8", (void *)view_user_interaction},
    {"setUserInteractionEnabled:", "v20@0:8B16", (void *)view_set_user_interaction},
    {"addSubview:", "v24@0:8@16", (void *)view_add_subview},
    {"removeFromSuperview", "v16@0:8", (void *)view_remove_from_superview},
    {"subviews", "@16@0:8", (void *)view_subviews},
    {"superview", "@16@0:8", (void *)view_superview},
    {"window", "@16@0:8", (void *)view_window},
    {"hitTest:withEvent:", "@40@0:8{CGPoint=dd}16@32", (void *)view_hit_test},
    {"pointInside:withEvent:", "B40@0:8{CGPoint=dd}16@32",
     (void *)view_point_inside},
    {"convertPoint:toView:", "{CGPoint=dd}40@0:8{CGPoint=dd}16@32",
     (void *)view_convert_to},
    {"convertPoint:fromView:", "{CGPoint=dd}40@0:8{CGPoint=dd}16@32",
     (void *)view_convert_from},
    {"setNeedsDisplay", "v16@0:8", (void *)view_noop},
    {"setNeedsLayout", "v16@0:8", (void *)view_noop},
    {"layoutIfNeeded", "v16@0:8", (void *)view_layout_if_needed},
    {"layoutSubviews", "v16@0:8", (void *)view_noop},
    {"clipsToBounds", "B16@0:8", (void *)view_clips},
    {"setClipsToBounds:", "v20@0:8B16", (void *)view_set_clips},
    {"contentMode", "q16@0:8", (void *)view_content_mode},
    {"setContentMode:", "v24@0:8q16", (void *)view_set_content_mode},
    {"translatesAutoresizingMaskIntoConstraints", "B16@0:8",
     (void *)view_translates},
    {"setTranslatesAutoresizingMaskIntoConstraints:", "v20@0:8B16",
     (void *)view_set_translates},
    {"addConstraint:", "v24@0:8@16", (void *)view_add_constraint_m},
    {"addConstraints:", "v24@0:8@16", (void *)view_add_constraints_m},
    {"removeConstraint:", "v24@0:8@16", (void *)view_remove_constraint_m},
    {"constraints", "@16@0:8", (void *)view_constraints_m},
    {"leadingAnchor", "@16@0:8", (void *)view_leading_anchor},
    {"trailingAnchor", "@16@0:8", (void *)view_trailing_anchor},
    {"topAnchor", "@16@0:8", (void *)view_top_anchor},
    {"bottomAnchor", "@16@0:8", (void *)view_bottom_anchor},
    {"widthAnchor", "@16@0:8", (void *)view_width_anchor},
    {"heightAnchor", "@16@0:8", (void *)view_height_anchor},
    {"centerXAnchor", "@16@0:8", (void *)view_center_x_anchor},
    {"centerYAnchor", "@16@0:8", (void *)view_center_y_anchor},
};
InaHostClassDef ina_def_UIView = {
    .methods = {sizeof(uiview_methods) / sizeof(uiview_methods[0]), uiview_methods},
    .class_methods = {0, NULL},
    .name = "UIView", .super_name = "UIResponder", .instance_size = sizeof(InaUIView),
};

/* ---------- Auto Layout: NSLayoutConstraint / NSLayoutAnchor ----------
   Basic iterative solver (Gauss-Seidel projection): each pass applies
   every active constraint to its first item, in priority order, until
   the largest residual is negligible. Attribute values are compared in
   window coordinates (frame origins summed up the superview chain,
   ignoring scroll offsets), so child-vs-parent and sibling equations
   mean what they mean in UIKit. Solving happens on layoutIfNeeded and
   before rendering/tap simulation, not synchronously on activation.
   translatesAutoresizingMaskIntoConstraints is stored and reported but
   does not generate autoresizing constraints; an explicitly activated
   constraint is applied to its first item either way. */
static void **all_constraints;
static long all_constraint_count, all_constraint_cap;
static void constraint_registry_add(void *constraint) {
    for (long i = 0; i < all_constraint_count; i++)
        if (all_constraints[i] == constraint) return;
    if (all_constraint_count == all_constraint_cap) {
        all_constraint_cap = all_constraint_cap ? all_constraint_cap * 2 : 16;
        all_constraints = realloc(all_constraints,
                                  sizeof(void *) * (size_t)all_constraint_cap);
    }
    retain_obj(constraint); /* registry keeps constraints alive */
    all_constraints[all_constraint_count++] = constraint;
}
static void *superview_of(void *obj) {
    return is_view(obj) ? ((InaUIView *)obj)->superview : NULL;
}
static void *common_ancestor(void *a, void *b) {
    if (!is_view(a) || !is_view(b)) return NULL;
    for (void *x = a; x; x = superview_of(x))
        for (void *y = b; y; y = superview_of(y))
            if (x == y) return x;
    return NULL;
}
static void *constraint_new(InaClass *cls, void *first, long first_attr,
                            long relation, void *second, long second_attr,
                            double multiplier, double constant) {
    InaNSLayoutConstraint *c = ina_alloc_object(cls);
    retain_obj(first);
    retain_obj(second);
    c->first_item = first;
    c->first_attribute = first_attr;
    c->relation = relation;
    c->second_item = second;
    c->second_attribute = second_attr;
    c->multiplier = multiplier;
    c->constant = constant;
    c->priority = 1000;
    constraint_registry_add(c);
    return c;
}
static void *constraint_with_item(InaClass *cls, void *sel, void *first,
                                  long first_attr, long relation, void *second,
                                  long second_attr, double multiplier,
                                  double constant) {
    (void)sel;
    return constraint_new(cls, first, first_attr, relation, second,
                          second_attr, multiplier, constant);
}
static void constraint_set_active(void *constraint, int active) {
    InaNSLayoutConstraint *c = constraint;
    if (!c) return;
    c->active = active;
    if (active) {
        if (!c->owner) c->owner = common_ancestor(c->first_item, c->second_item);
        if (!c->owner) c->owner = superview_of(c->first_item);
        if (!c->owner) c->owner = c->first_item;
    } else {
        c->owner = NULL;
    }
}
static void constraint_activate_array(InaClass *cls, void *sel, void *array) {
    (void)cls; (void)sel;
    for (long i = 0, n = array_count(array); i < n; i++)
        constraint_set_active(array_at(array, i), 1);
}
static void constraint_deactivate_array(InaClass *cls, void *sel, void *array) {
    (void)cls; (void)sel;
    for (long i = 0, n = array_count(array); i < n; i++)
        constraint_set_active(array_at(array, i), 0);
}
static void *constraint_first_item(void *self, void *sel) {
    (void)sel; return ((InaNSLayoutConstraint *)self)->first_item;
}
static long constraint_first_attribute(void *self, void *sel) {
    (void)sel; return ((InaNSLayoutConstraint *)self)->first_attribute;
}
static long constraint_relation(void *self, void *sel) {
    (void)sel; return ((InaNSLayoutConstraint *)self)->relation;
}
static void *constraint_second_item(void *self, void *sel) {
    (void)sel; return ((InaNSLayoutConstraint *)self)->second_item;
}
static long constraint_second_attribute(void *self, void *sel) {
    (void)sel; return ((InaNSLayoutConstraint *)self)->second_attribute;
}
static double constraint_multiplier(void *self, void *sel) {
    (void)sel; return ((InaNSLayoutConstraint *)self)->multiplier;
}
static double constraint_constant(void *self, void *sel) {
    (void)sel; return ((InaNSLayoutConstraint *)self)->constant;
}
static void constraint_set_constant(void *self, void *sel, double constant) {
    (void)sel; ((InaNSLayoutConstraint *)self)->constant = constant;
}
static int constraint_is_active(void *self, void *sel) {
    (void)sel; return ((InaNSLayoutConstraint *)self)->active;
}
static void constraint_set_active_m(void *self, void *sel, int active) {
    (void)sel; constraint_set_active(self, active);
}
static double constraint_priority(void *self, void *sel) {
    (void)sel; return ((InaNSLayoutConstraint *)self)->priority;
}
static void constraint_set_priority(void *self, void *sel, double priority) {
    (void)sel; ((InaNSLayoutConstraint *)self)->priority = priority;
}
static const InaHostMethod nslayoutconstraint_class_methods[] = {
    {"constraintWithItem:attribute:relatedBy:toItem:attribute:multiplier:constant:",
     "@72@0:8@16q24q32@40q48d56d64", (void *)constraint_with_item},
    {"activateConstraints:", "v24@0:8@16", (void *)constraint_activate_array},
    {"deactivateConstraints:", "v24@0:8@16",
     (void *)constraint_deactivate_array},
};
static const InaHostMethod nslayoutconstraint_methods[] = {
    {"firstItem", "@16@0:8", (void *)constraint_first_item},
    {"firstAttribute", "q16@0:8", (void *)constraint_first_attribute},
    {"relation", "q16@0:8", (void *)constraint_relation},
    {"secondItem", "@16@0:8", (void *)constraint_second_item},
    {"secondAttribute", "q16@0:8", (void *)constraint_second_attribute},
    {"multiplier", "d16@0:8", (void *)constraint_multiplier},
    {"constant", "d16@0:8", (void *)constraint_constant},
    {"setConstant:", "v24@0:8d16", (void *)constraint_set_constant},
    {"isActive", "B16@0:8", (void *)constraint_is_active},
    {"setActive:", "v20@0:8B16", (void *)constraint_set_active_m},
    {"priority", "d16@0:8", (void *)constraint_priority},
    {"setPriority:", "v24@0:8d16", (void *)constraint_set_priority},
};
InaHostClassDef ina_def_NSLayoutConstraint = {
    .methods = {sizeof(nslayoutconstraint_methods) /
                sizeof(nslayoutconstraint_methods[0]),
                nslayoutconstraint_methods},
    .class_methods = {sizeof(nslayoutconstraint_class_methods) /
                      sizeof(nslayoutconstraint_class_methods[0]),
                      nslayoutconstraint_class_methods},
    .name = "NSLayoutConstraint", .super_name = "NSObject",
    .instance_size = sizeof(InaNSLayoutConstraint),
};

static const long anchor_attributes[8] = {
    INA_LAYOUT_LEADING, INA_LAYOUT_TRAILING, INA_LAYOUT_TOP,
    INA_LAYOUT_BOTTOM, INA_LAYOUT_WIDTH, INA_LAYOUT_HEIGHT,
    INA_LAYOUT_CENTER_X, INA_LAYOUT_CENTER_Y
};
static void *view_anchor(void *view, long index) {
    InaUIView *v = view;
    int cached = view_has_layout_fields(view);
    if (cached && v->anchors[index]) return v->anchors[index];
    InaClass *cls = index == 4 || index == 5
        ? &ina_def_NSLayoutDimension.cls
        : index == 2 || index == 3 || index == 7
            ? &ina_def_NSLayoutYAxisAnchor.cls
            : &ina_def_NSLayoutXAxisAnchor.cls;
    InaNSLayoutAnchor *anchor = ina_alloc_object(cls);
    anchor->view = view;
    anchor->attribute = anchor_attributes[index];
    if (cached) v->anchors[index] = anchor; /* cache holds the alloc */
    return anchor;
}
static void *anchor_make_constraint(void *self, long relation,
                                    void *other_anchor, double multiplier,
                                    double constant) {
    InaNSLayoutAnchor *anchor = self;
    void *second = NULL;
    long second_attr = INA_LAYOUT_NOT_AN_ATTRIBUTE;
    if (other_anchor) {
        if (!ina_is_kind_of(other_anchor, &ina_def_NSLayoutAnchor.cls))
            return NULL;
        InaNSLayoutAnchor *other = other_anchor;
        second = other->view;
        second_attr = other->attribute;
    }
    return constraint_new(&ina_def_NSLayoutConstraint.cls, anchor->view,
                          anchor->attribute, relation, second, second_attr,
                          multiplier, constant);
}
static void *anchor_equal_anchor(void *self, void *sel, void *other) {
    (void)sel;
    return anchor_make_constraint(self, INA_LAYOUT_EQUAL, other, 1, 0);
}
static void *anchor_equal_anchor_constant(void *self, void *sel, void *other,
                                          double constant) {
    (void)sel;
    return anchor_make_constraint(self, INA_LAYOUT_EQUAL, other, 1, constant);
}
static void *anchor_greater_anchor_constant(void *self, void *sel,
                                            void *other, double constant) {
    (void)sel;
    return anchor_make_constraint(self, INA_LAYOUT_GREATER_THAN_OR_EQUAL,
                                  other, 1, constant);
}
static void *anchor_less_anchor_constant(void *self, void *sel, void *other,
                                         double constant) {
    (void)sel;
    return anchor_make_constraint(self, INA_LAYOUT_LESS_THAN_OR_EQUAL,
                                  other, 1, constant);
}
static void *anchor_equal_anchor_multiplier_constant(void *self, void *sel,
                                                     void *other,
                                                     double multiplier,
                                                     double constant) {
    (void)sel;
    return anchor_make_constraint(self, INA_LAYOUT_EQUAL, other, multiplier,
                                  constant);
}
static void *anchor_equal_constant(void *self, void *sel, double constant) {
    (void)sel;
    return anchor_make_constraint(self, INA_LAYOUT_EQUAL, NULL, 1, constant);
}
static void *anchor_greater_constant(void *self, void *sel, double constant) {
    (void)sel;
    return anchor_make_constraint(self, INA_LAYOUT_GREATER_THAN_OR_EQUAL,
                                  NULL, 1, constant);
}
static void *anchor_less_constant(void *self, void *sel, double constant) {
    (void)sel;
    return anchor_make_constraint(self, INA_LAYOUT_LESS_THAN_OR_EQUAL,
                                  NULL, 1, constant);
}
static const InaHostMethod nslayoutanchor_methods[] = {
    {"constraintEqualToAnchor:", "@24@0:8@16", (void *)anchor_equal_anchor},
    {"constraintEqualToAnchor:constant:", "@32@0:8@16d24",
     (void *)anchor_equal_anchor_constant},
    {"constraintGreaterThanOrEqualToAnchor:constant:", "@32@0:8@16d24",
     (void *)anchor_greater_anchor_constant},
    {"constraintLessThanOrEqualToAnchor:constant:", "@32@0:8@16d24",
     (void *)anchor_less_anchor_constant},
    {"constraintEqualToAnchor:multiplier:constant:", "@40@0:8@16d24d32",
     (void *)anchor_equal_anchor_multiplier_constant},
    {"constraintEqualToConstant:", "@24@0:8d16",
     (void *)anchor_equal_constant},
    {"constraintGreaterThanOrEqualToConstant:", "@24@0:8d16",
     (void *)anchor_greater_constant},
    {"constraintLessThanOrEqualToConstant:", "@24@0:8d16",
     (void *)anchor_less_constant},
};
InaHostClassDef ina_def_NSLayoutAnchor = {
    .methods = {sizeof(nslayoutanchor_methods) /
                sizeof(nslayoutanchor_methods[0]), nslayoutanchor_methods},
    .class_methods = {0, NULL},
    .name = "NSLayoutAnchor", .super_name = "NSObject",
    .instance_size = sizeof(InaNSLayoutAnchor),
};
InaHostClassDef ina_def_NSLayoutXAxisAnchor = {
    .methods = {0, NULL}, .class_methods = {0, NULL},
    .name = "NSLayoutXAxisAnchor", .super_name = "NSLayoutAnchor",
    .instance_size = sizeof(InaNSLayoutAnchor),
};
InaHostClassDef ina_def_NSLayoutYAxisAnchor = {
    .methods = {0, NULL}, .class_methods = {0, NULL},
    .name = "NSLayoutYAxisAnchor", .super_name = "NSLayoutAnchor",
    .instance_size = sizeof(InaNSLayoutAnchor),
};
InaHostClassDef ina_def_NSLayoutDimension = {
    .methods = {0, NULL}, .class_methods = {0, NULL},
    .name = "NSLayoutDimension", .super_name = "NSLayoutAnchor",
    .instance_size = sizeof(InaNSLayoutAnchor),
};

/* addConstraint: installs on the receiver and activates (modern UIKit
   behaviour). The solver itself uses the global registry, so a
   constraint activated before its views join a hierarchy still solves
   once they do. */
static void view_add_constraint(void *view, void *constraint) {
    if (!constraint ||
        !ina_is_kind_of(constraint, &ina_def_NSLayoutConstraint.cls))
        return;
    constraint_registry_add(constraint);
    InaNSLayoutConstraint *c = constraint;
    c->owner = view;
    c->active = 1;
}
static void view_remove_constraint(void *view, void *constraint) {
    if (!constraint ||
        !ina_is_kind_of(constraint, &ina_def_NSLayoutConstraint.cls))
        return;
    InaNSLayoutConstraint *c = constraint;
    if (c->owner == view ||
        common_ancestor(c->first_item, c->second_item) == view) {
        c->active = 0;
        c->owner = NULL;
    }
}
static void *view_constraints(void *view) {
    void **items = malloc(sizeof(void *) *
                          (size_t)(all_constraint_count > 0
                                       ? all_constraint_count : 1));
    long n = 0;
    for (long i = 0; i < all_constraint_count; i++) {
        InaNSLayoutConstraint *c = all_constraints[i];
        if (c->active && (c->owner == view ||
                          common_ancestor(c->first_item, c->second_item) == view))
            items[n++] = c;
    }
    void *array = ina_nsarray_new(items, n);
    free(items);
    return array;
}

/* solver */
static InaRect layout_absolute_frame(void *view) {
    InaUIView *v = view;
    InaRect r = v->frame;
    for (InaUIView *p = v->superview; p; p = p->superview) {
        r.origin.x += p->frame.origin.x;
        r.origin.y += p->frame.origin.y;
    }
    return r;
}
static int attr_axis(long attr) {
    switch (attr) {
    case INA_LAYOUT_LEFT: case INA_LAYOUT_RIGHT:
    case INA_LAYOUT_LEADING: case INA_LAYOUT_TRAILING:
    case INA_LAYOUT_WIDTH: case INA_LAYOUT_CENTER_X:
    case INA_LAYOUT_LEFT_MARGIN: case INA_LAYOUT_RIGHT_MARGIN:
    case INA_LAYOUT_LEADING_MARGIN: case INA_LAYOUT_TRAILING_MARGIN:
        return 0;
    case INA_LAYOUT_TOP: case INA_LAYOUT_BOTTOM:
    case INA_LAYOUT_HEIGHT: case INA_LAYOUT_CENTER_Y:
    case INA_LAYOUT_LAST_BASELINE: case INA_LAYOUT_FIRST_BASELINE:
    case INA_LAYOUT_TOP_MARGIN: case INA_LAYOUT_BOTTOM_MARGIN:
        return 1;
    default:
        return -1;
    }
}
static double attr_value(void *view, long attr) {
    InaRect abs = layout_absolute_frame(view);
    switch (attr) {
    case INA_LAYOUT_LEFT: case INA_LAYOUT_LEADING:
    case INA_LAYOUT_LEFT_MARGIN: case INA_LAYOUT_LEADING_MARGIN:
        return abs.origin.x; /* LTR: leading == left */
    case INA_LAYOUT_RIGHT: case INA_LAYOUT_TRAILING:
    case INA_LAYOUT_RIGHT_MARGIN: case INA_LAYOUT_TRAILING_MARGIN:
        return abs.origin.x + abs.size.width;
    case INA_LAYOUT_TOP: case INA_LAYOUT_TOP_MARGIN:
        return abs.origin.y;
    case INA_LAYOUT_BOTTOM: case INA_LAYOUT_BOTTOM_MARGIN:
    case INA_LAYOUT_LAST_BASELINE:
        return abs.origin.y + abs.size.height;
    case INA_LAYOUT_FIRST_BASELINE:
        return abs.origin.y + abs.size.height * 0.8; /* approximation */
    case INA_LAYOUT_WIDTH: return abs.size.width;
    case INA_LAYOUT_HEIGHT: return abs.size.height;
    case INA_LAYOUT_CENTER_X: return abs.origin.x + abs.size.width / 2;
    case INA_LAYOUT_CENTER_Y: return abs.origin.y + abs.size.height / 2;
    default: return 0;
    }
}
static int constraint_pins(void *view, long attr) {
    for (long i = 0; i < all_constraint_count; i++) {
        InaNSLayoutConstraint *c = all_constraints[i];
        if (c->active && c->first_item == view &&
            c->first_attribute == attr && c->relation == INA_LAYOUT_EQUAL)
            return 1;
    }
    return 0;
}
static int size_is_pinned(void *view, int axis) {
    return constraint_pins(view, axis == 0 ? INA_LAYOUT_WIDTH
                                           : INA_LAYOUT_HEIGHT);
}
static int origin_is_pinned(void *view, int axis) {
    if (axis == 0)
        return constraint_pins(view, INA_LAYOUT_LEADING) ||
               constraint_pins(view, INA_LAYOUT_LEFT) ||
               constraint_pins(view, INA_LAYOUT_CENTER_X);
    return constraint_pins(view, INA_LAYOUT_TOP) ||
           constraint_pins(view, INA_LAYOUT_CENTER_Y);
}
static void apply_constraint_delta(InaNSLayoutConstraint *c, double err) {
    void *view = c->first_item;
    long attr = c->first_attribute;
    int axis = attr_axis(attr);
    InaRect f = ((InaUIView *)view)->frame;
    double *origin = axis == 0 ? &f.origin.x : &f.origin.y;
    double *size = axis == 0 ? &f.size.width : &f.size.height;
    int is_origin = attr == INA_LAYOUT_LEFT || attr == INA_LAYOUT_LEADING ||
                    attr == INA_LAYOUT_TOP ||
                    attr == INA_LAYOUT_LEFT_MARGIN ||
                    attr == INA_LAYOUT_LEADING_MARGIN ||
                    attr == INA_LAYOUT_TOP_MARGIN;
    int is_size = attr == INA_LAYOUT_WIDTH || attr == INA_LAYOUT_HEIGHT;
    int is_center = attr == INA_LAYOUT_CENTER_X ||
                    attr == INA_LAYOUT_CENTER_Y;
    if (is_origin) {
        *origin += err;
    } else if (is_size) {
        *size += err;
        if (*size < 0) *size = 0;
    } else if (is_center) {
        if (origin_is_pinned(view, axis) && !size_is_pinned(view, axis)) {
            *size += 2 * err;
            if (*size < 0) *size = 0;
        } else {
            *origin += err;
        }
    } else { /* trailing/right/bottom/baseline: grow unless size pinned */
        if (size_is_pinned(view, axis) && !origin_is_pinned(view, axis)) {
            *origin += err;
        } else {
            *size += err;
            if (*size < 0) *size = 0;
        }
    }
    view_set_frame(view, NULL, f);
}
static void solve_constraints(void) {
    InaNSLayoutConstraint **list = malloc(
        sizeof(void *) * (size_t)(all_constraint_count > 0
                                      ? all_constraint_count : 1));
    long n = 0;
    for (long i = 0; i < all_constraint_count; i++) {
        InaNSLayoutConstraint *c = all_constraints[i];
        if (!c->active || !is_view(c->first_item)) continue;
        if (ina_is_kind_of(c->first_item, &ina_def_UIWindow.cls)) continue;
        if (attr_axis(c->first_attribute) < 0) continue;
        if (c->second_item && !is_view(c->second_item)) continue;
        list[n++] = c;
    }
    /* low priority first, so higher priority wins the last word */
    for (long i = 1; i < n; i++) {
        InaNSLayoutConstraint *tmp = list[i];
        long j = i - 1;
        while (j >= 0 && list[j]->priority > tmp->priority) {
            list[j + 1] = list[j];
            j--;
        }
        list[j + 1] = tmp;
    }
    for (int pass = 0; pass < 200; pass++) {
        double max_err = 0;
        for (long i = 0; i < n; i++) {
            InaNSLayoutConstraint *c = list[i];
            double lhs = attr_value(c->first_item, c->first_attribute);
            double rhs = c->second_item &&
                                 c->second_attribute !=
                                     INA_LAYOUT_NOT_AN_ATTRIBUTE
                             ? c->multiplier *
                                       attr_value(c->second_item,
                                                  c->second_attribute) +
                                   c->constant
                             : c->constant;
            double err = rhs - lhs;
            if (c->relation == INA_LAYOUT_LESS_THAN_OR_EQUAL && err >= 0)
                continue;
            if (c->relation == INA_LAYOUT_GREATER_THAN_OR_EQUAL && err <= 0)
                continue;
            if (fabs(err) > max_err) max_err = fabs(err);
            if (fabs(err) > 1e-9) apply_constraint_delta(c, err);
        }
        if (max_err < 1e-4) break;
    }
    free(list);
}
static void call_layout_subviews(void *view) {
    if (!is_view(view)) return;
    if (ina_responds(view, "layoutSubviews"))
        ina_msg0(view, "layoutSubviews");
    InaUIView *v = view;
    long n = v->sub_count;
    void **subs = malloc(sizeof(void *) * (size_t)(n > 0 ? n : 1));
    for (long i = 0; i < n; i++) subs[i] = v->subviews[i];
    for (long i = 0; i < n; i++) call_layout_subviews(subs[i]);
    free(subs);
}
void ina_layout_if_needed(void *view) {
    static int in_progress;
    if (in_progress) return; /* layoutSubviews calling back in */
    in_progress = 1;
    sync_navigation_controllers();
    solve_constraints();
    if (view) call_layout_subviews(view);
    solve_constraints(); /* layoutSubviews may have moved containers */
    sync_navigation_controllers();
    in_progress = 0;
}

/* ---------- UILabel ---------- */
static void *label_init_with_frame(void *self, void *sel, InaRect frame) {
    view_init_with_frame(self, sel, frame);
    InaUILabel *l = self;
    l->view.user_interaction = 0;
    l->font = font_system(&ina_def_UIFont.cls, NULL, 17);
    l->text_color = color_black(&ina_def_UIColor.cls, NULL);
    l->number_of_lines = 1;
    return self;
}
static void *label_text(void *self, void *sel) { (void)sel; return ((InaUILabel *)self)->text; }
static void label_set_text(void *self, void *sel, void *text) {
    (void)sel;
    retain_obj(text);
    ((InaUILabel *)self)->text = text;
}
static void *label_font(void *self, void *sel) { (void)sel; return ((InaUILabel *)self)->font; }
static void label_set_font(void *self, void *sel, void *font) {
    (void)sel;
    retain_obj(font);
    ((InaUILabel *)self)->font = font;
}
static void *label_text_color(void *self, void *sel) {
    (void)sel; return ((InaUILabel *)self)->text_color;
}
static void label_set_text_color(void *self, void *sel, void *color) {
    (void)sel;
    retain_obj(color);
    ((InaUILabel *)self)->text_color = color;
}
static long label_alignment(void *self, void *sel) {
    (void)sel; return ((InaUILabel *)self)->alignment;
}
static void label_set_alignment(void *self, void *sel, long a) {
    (void)sel; ((InaUILabel *)self)->alignment = a;
}
static void label_set_number_of_lines(void *self, void *sel, long n) {
    (void)sel; ((InaUILabel *)self)->number_of_lines = n;
}
static void *label_init(void *self, void *sel) {
    return label_init_with_frame(self, sel, (InaRect){{0, 0}, {0, 0}});
}
static const InaHostMethod uilabel_methods[] = {
    {"initWithFrame:", "@48@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16", (void *)label_init_with_frame},
    {"init", "@16@0:8", (void *)label_init},
    {"text", "@16@0:8", (void *)label_text},
    {"setText:", "v24@0:8@16", (void *)label_set_text},
    {"font", "@16@0:8", (void *)label_font},
    {"setFont:", "v24@0:8@16", (void *)label_set_font},
    {"textColor", "@16@0:8", (void *)label_text_color},
    {"setTextColor:", "v24@0:8@16", (void *)label_set_text_color},
    {"textAlignment", "q16@0:8", (void *)label_alignment},
    {"setTextAlignment:", "v24@0:8q16", (void *)label_set_alignment},
    {"setNumberOfLines:", "v24@0:8q16", (void *)label_set_number_of_lines},
};
InaHostClassDef ina_def_UILabel = {
    .methods = {sizeof(uilabel_methods) / sizeof(uilabel_methods[0]), uilabel_methods},
    .class_methods = {0, NULL},
    .name = "UILabel", .super_name = "UIView", .instance_size = sizeof(InaUILabel),
};

/* ---------- UIControl / UIButton ----------
   Pressed/enabled/selected state and the target list live in a side
   table keyed by the control pointer, NOT in InaUIControl: appending
   fields there would shift InaUIButton's title ivars and break guest
   UIButton subclasses compiled against the old header. Entries are
   never freed (controls are retained by the view tree; the table is
   bounded by the number of controls ever touched). A control with no
   entry is enabled, not highlighted/selected/tracking. */
typedef struct {
    void *target;
    const char *action; /* SEL */
    unsigned long events;
} InaControlTarget;
typedef struct {
    void *control;
    int highlighted, enabled, selected, tracking, touch_inside;
    InaControlTarget *targets;
    long target_count, target_cap;
} InaControlState;
static InaControlState *control_states;
static long control_state_count, control_state_cap;
static InaControlState *control_state(void *control, int create) {
    for (long i = 0; i < control_state_count; i++)
        if (control_states[i].control == control) return &control_states[i];
    if (!create) return NULL;
    if (control_state_count == control_state_cap) {
        control_state_cap = control_state_cap ? control_state_cap * 2 : 8;
        control_states = realloc(control_states,
                                 sizeof(*control_states) *
                                     (size_t)control_state_cap);
    }
    InaControlState *st = &control_states[control_state_count++];
    memset(st, 0, sizeof(*st));
    st->control = control;
    st->enabled = 1;
    retain_obj(control); /* table keeps the key alive */
    return st;
}
static int control_is_enabled(void *control) {
    InaControlState *st = control_state(control, 0);
    return st ? st->enabled : 1;
}
static void control_add_target(void *self, void *sel, void *target,
                               const char *action, unsigned long events) {
    (void)sel;
    if (!target || !action || !events) return;
    InaControlState *st = control_state(self, 1);
    for (long i = 0; i < st->target_count; i++)
        if (st->targets[i].target == target &&
            !strcmp(st->targets[i].action, action)) {
            st->targets[i].events |= events; /* re-registering merges */
            return;
        }
    if (st->target_count == st->target_cap) {
        st->target_cap = st->target_cap ? st->target_cap * 2 : 4;
        st->targets = realloc(st->targets,
                              sizeof(*st->targets) * (size_t)st->target_cap);
    }
    retain_obj(target);
    st->targets[st->target_count++] =
        (InaControlTarget){target, action, events};
    /* mirror the first registration into the legacy ivars */
    InaUIControl *c = self;
    if (!c->target) {
        c->target = target;
        c->action = action;
        c->events = events;
    }
}
static void control_remove_target(void *self, void *sel, void *target,
                                  const char *action,
                                  unsigned long events) {
    (void)sel;
    InaControlState *st = control_state(self, 0);
    if (!st) return;
    for (long i = 0; i < st->target_count; i++) {
        InaControlTarget *t = &st->targets[i];
        if (target && t->target != target) continue;
        if (action && strcmp(t->action, action)) continue;
        t->events &= ~events;
        if (!t->events) {
            memmove(&st->targets[i], &st->targets[i + 1],
                    sizeof(*t) * (size_t)(st->target_count - i - 1));
            st->target_count--;
            i--;
        }
    }
}
/* Fire every target registered for any bit in `events`, once each.
   The old implementation ignored the mask and fired the single target
   for every event. Actions may take (sender) or (sender, event);
   a nil event is passed for programmatic sendActions. */
static void control_send_actions_event(void *self, unsigned long events,
                                       void *event) {
    InaControlState *st = control_state(self, 0);
    if (!st || !events) return;
    /* copy: a handler may add/remove targets while we iterate */
    long n = st->target_count;
    InaControlTarget *copy = malloc(sizeof(*copy) * (size_t)(n ? n : 1));
    memcpy(copy, st->targets, sizeof(*copy) * (size_t)n);
    for (long i = 0; i < n; i++) {
        if (!(copy[i].events & events)) continue;
        if (!ina_responds(copy[i].target, copy[i].action)) continue;
        int colons = 0;
        for (const char *p = copy[i].action; *p; p++)
            if (*p == ':') colons++;
        InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)copy[i].target,
                                            copy[i].action);
        if (!imp) continue;
        if (colons >= 2)
            ((void (*)(void *, void *, void *, void *))imp)(
                copy[i].target, (void *)copy[i].action, self, event);
        else if (colons == 1)
            ((void (*)(void *, void *, void *))imp)(
                copy[i].target, (void *)copy[i].action, self);
        else
            ((void (*)(void *, void *))imp)(copy[i].target,
                                            (void *)copy[i].action);
    }
    free(copy);
}
static void control_send_actions(void *self, void *sel, unsigned long events) {
    (void)sel;
    control_send_actions_event(self, events, NULL);
}
static unsigned long control_state_bits(void *self, void *sel) {
    (void)sel;
    InaControlState *st = control_state(self, 0);
    unsigned long bits = INA_CONTROL_STATE_NORMAL;
    if (st && st->highlighted) bits |= INA_CONTROL_STATE_HIGHLIGHTED;
    if (!control_is_enabled(self)) bits |= INA_CONTROL_STATE_DISABLED;
    if (st && st->selected) bits |= INA_CONTROL_STATE_SELECTED;
    return bits;
}
static int control_highlighted(void *self, void *sel) {
    (void)sel;
    InaControlState *st = control_state(self, 0);
    return st ? st->highlighted : 0;
}
static void control_set_highlighted(void *self, void *sel, int on) {
    (void)sel;
    control_state(self, 1)->highlighted = on ? 1 : 0;
}
static int control_enabled(void *self, void *sel) {
    (void)sel;
    return control_is_enabled(self);
}
static void control_set_enabled(void *self, void *sel, int on) {
    (void)sel;
    InaControlState *st = control_state(self, 1);
    st->enabled = on ? 1 : 0;
    if (!st->enabled) st->highlighted = 0;
}
static int control_selected(void *self, void *sel) {
    (void)sel;
    InaControlState *st = control_state(self, 0);
    return st ? st->selected : 0;
}
static void control_set_selected(void *self, void *sel, int on) {
    (void)sel;
    control_state(self, 1)->selected = on ? 1 : 0;
}
static int control_tracking(void *self, void *sel) {
    (void)sel;
    InaControlState *st = control_state(self, 0);
    return st ? st->tracking : 0;
}
static int control_touch_inside(void *self, void *sel) {
    (void)sel;
    InaControlState *st = control_state(self, 0);
    return st ? st->touch_inside : 0;
}
static const InaHostMethod uicontrol_methods[] = {
    {"addTarget:action:forControlEvents:", "v40@0:8@16:24Q32", (void *)control_add_target},
    {"removeTarget:action:forControlEvents:", "v40@0:8@16:24Q32",
     (void *)control_remove_target},
    {"sendActionsForControlEvents:", "v24@0:8Q16", (void *)control_send_actions},
    {"state", "Q16@0:8", (void *)control_state_bits},
    {"isHighlighted", "B16@0:8", (void *)control_highlighted},
    {"setHighlighted:", "v20@0:8B16", (void *)control_set_highlighted},
    {"isEnabled", "B16@0:8", (void *)control_enabled},
    {"setEnabled:", "v20@0:8B16", (void *)control_set_enabled},
    {"isSelected", "B16@0:8", (void *)control_selected},
    {"setSelected:", "v20@0:8B16", (void *)control_set_selected},
    {"isTracking", "B16@0:8", (void *)control_tracking},
    {"isTouchInside", "B16@0:8", (void *)control_touch_inside},
};
InaHostClassDef ina_def_UIControl = {
    .methods = {sizeof(uicontrol_methods) / sizeof(uicontrol_methods[0]),
                uicontrol_methods},
    .class_methods = {0, NULL},
    .name = "UIControl", .super_name = "UIView", .instance_size = sizeof(InaUIControl),
};

static void *button_init_with_frame(void *self, void *sel, InaRect frame) {
    view_init_with_frame(self, sel, frame);
    InaUIButton *b = self;
    b->title_color = color_white(&ina_def_UIColor.cls, NULL);
    b->title_font = font_system(&ina_def_UIFont.cls, NULL, 17);
    if (!b->control.view.background_color)
        b->control.view.background_color = color_system_blue(&ina_def_UIColor.cls, NULL);
    return self;
}
static void *button_with_type(InaClass *cls, void *sel, long type) {
    (void)sel; (void)type;
    void *obj = ina_alloc_object(cls);
    return button_init_with_frame(obj, NULL, (InaRect){{0, 0}, {0, 0}});
}
static void button_set_title(void *self, void *sel, void *title, unsigned long state) {
    (void)sel; (void)state;
    retain_obj(title);
    ((InaUIButton *)self)->title = title;
}
static void *button_title(void *self, void *sel, unsigned long state) {
    (void)sel; (void)state;
    return ((InaUIButton *)self)->title;
}
static void button_set_title_color(void *self, void *sel, void *color, unsigned long state) {
    (void)sel; (void)state;
    retain_obj(color);
    ((InaUIButton *)self)->title_color = color;
}
static void *button_init(void *self, void *sel) {
    return button_init_with_frame(self, sel, (InaRect){{0, 0}, {0, 0}});
}
static const InaHostMethod uibutton_methods[] = {
    {"initWithFrame:", "@48@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16", (void *)button_init_with_frame},
    {"init", "@16@0:8", (void *)button_init},
    {"setTitle:forState:", "v32@0:8@16Q24", (void *)button_set_title},
    {"titleForState:", "@24@0:8Q16", (void *)button_title},
    {"currentTitle", "@16@0:8", (void *)button_title},
    {"setTitleColor:forState:", "v32@0:8@16Q24", (void *)button_set_title_color},
};
static const InaHostMethod uibutton_class_methods[] = {
    {"buttonWithType:", "@24@0:8q16", (void *)button_with_type},
};
InaHostClassDef ina_def_UIButton = {
    .methods = {sizeof(uibutton_methods) / sizeof(uibutton_methods[0]), uibutton_methods},
    .class_methods = {1, uibutton_class_methods},
    .name = "UIButton", .super_name = "UIControl", .instance_size = sizeof(InaUIButton),
};

/* ---------- UIScrollView ----------
   contentOffset is stored exactly as set (no clamping to contentSize,
   no contentInset); it shifts subviews in rendering, absolute frames
   and hit testing, and is mirrored into bounds.origin like UIKit.
   No gesture/pan handling: offset changes are programmatic only. */
static void *scroll_init_with_frame(void *self, void *sel, InaRect frame) {
    view_init_with_frame(self, sel, frame); /* common init sets defaults */
    return self;
}
static void *scroll_init(void *self, void *sel) {
    return scroll_init_with_frame(self, sel, (InaRect){{0, 0}, {0, 0}});
}
static InaSize scroll_content_size(void *self, void *sel) {
    (void)sel; return ((InaUIScrollView *)self)->content_size;
}
static void scroll_set_content_size(void *self, void *sel, InaSize size) {
    (void)sel; ((InaUIScrollView *)self)->content_size = size;
}
static InaPoint scroll_content_offset(void *self, void *sel) {
    (void)sel; return ((InaUIScrollView *)self)->content_offset;
}
static void scroll_set_content_offset(void *self, void *sel, InaPoint offset) {
    (void)sel;
    InaUIScrollView *sv = self;
    sv->content_offset = offset;
    sv->view.bounds.origin = offset;
}
static void scroll_set_content_offset_animated(void *self, void *sel,
                                               InaPoint offset, int animated) {
    (void)animated; /* applied immediately; no animation engine */
    scroll_set_content_offset(self, sel, offset);
}
static void scroll_set_bounds(void *self, void *sel, InaRect bounds) {
    (void)sel;
    InaUIScrollView *sv = self;
    sv->view.bounds = bounds;
    sv->content_offset = bounds.origin;
}
static int scroll_enabled(void *self, void *sel) {
    (void)sel; return ((InaUIScrollView *)self)->scroll_enabled;
}
static void scroll_set_enabled(void *self, void *sel, int enabled) {
    (void)sel; ((InaUIScrollView *)self)->scroll_enabled = enabled;
}
static int scroll_bounces(void *self, void *sel) {
    (void)sel; return ((InaUIScrollView *)self)->bounces;
}
static void scroll_set_bounces(void *self, void *sel, int bounces) {
    (void)sel; ((InaUIScrollView *)self)->bounces = bounces;
}
static const InaHostMethod uiscrollview_methods[] = {
    {"initWithFrame:", "@48@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16",
     (void *)scroll_init_with_frame},
    {"init", "@16@0:8", (void *)scroll_init},
    {"contentSize", "{CGSize=dd}16@0:8", (void *)scroll_content_size},
    {"setContentSize:", "v32@0:8{CGSize=dd}16",
     (void *)scroll_set_content_size},
    {"contentOffset", "{CGPoint=dd}16@0:8", (void *)scroll_content_offset},
    {"setContentOffset:", "v32@0:8{CGPoint=dd}16",
     (void *)scroll_set_content_offset},
    {"setContentOffset:animated:", "v36@0:8{CGPoint=dd}16B32",
     (void *)scroll_set_content_offset_animated},
    {"setBounds:", "v48@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16",
     (void *)scroll_set_bounds},
    {"isScrollEnabled", "B16@0:8", (void *)scroll_enabled},
    {"setScrollEnabled:", "v20@0:8B16", (void *)scroll_set_enabled},
    {"bounces", "B16@0:8", (void *)scroll_bounces},
    {"setBounces:", "v20@0:8B16", (void *)scroll_set_bounces},
};
InaHostClassDef ina_def_UIScrollView = {
    .methods = {sizeof(uiscrollview_methods) /
                sizeof(uiscrollview_methods[0]), uiscrollview_methods},
    .class_methods = {0, NULL},
    .name = "UIScrollView", .super_name = "UIView",
    .instance_size = sizeof(InaUIScrollView),
};

/* ---------- UIImage / UIImageView ----------
   UIImage wraps an InaCGImage produced elsewhere (ImageIO); it does
   not own or free the pixels. No imageNamed:/data decoding here. */
static void *image_init_with_cgimage(void *self, void *sel, void *cg_image) {
    (void)sel;
    InaUIImage *image = self;
    image->cg_image = cg_image;
    image->scale = 1;
    return self;
}
static void *image_with_cgimage(InaClass *cls, void *sel, void *cg_image) {
    return image_init_with_cgimage(ina_alloc_object(cls), sel, cg_image);
}
static void *image_cgimage(void *self, void *sel) {
    (void)sel; return ((InaUIImage *)self)->cg_image;
}
static InaSize image_size(void *self, void *sel) {
    (void)sel;
    InaUIImage *image = self;
    InaCGImage *cg = image->cg_image;
    double scale = image->scale > 0 ? image->scale : 1;
    if (!cg) return (InaSize){0, 0};
    return (InaSize){cg->width / scale, cg->height / scale};
}
static double image_scale(void *self, void *sel) {
    (void)sel;
    double scale = ((InaUIImage *)self)->scale;
    return scale > 0 ? scale : 1;
}
static const InaHostMethod uiimage_class_methods[] = {
    {"imageWithCGImage:", "@24@0:8^v16", (void *)image_with_cgimage},
};
static const InaHostMethod uiimage_methods[] = {
    {"initWithCGImage:", "@24@0:8^v16", (void *)image_init_with_cgimage},
    {"CGImage", "^v16@0:8", (void *)image_cgimage},
    {"size", "{CGSize=dd}16@0:8", (void *)image_size},
    {"scale", "d16@0:8", (void *)image_scale},
};
InaHostClassDef ina_def_UIImage = {
    .methods = {sizeof(uiimage_methods) / sizeof(uiimage_methods[0]),
                uiimage_methods},
    .class_methods = {sizeof(uiimage_class_methods) /
                      sizeof(uiimage_class_methods[0]),
                      uiimage_class_methods},
    .name = "UIImage", .super_name = "NSObject",
    .instance_size = sizeof(InaUIImage),
};

static void *image_view_init_with_frame(void *self, void *sel, InaRect frame) {
    view_init_with_frame(self, sel, frame); /* common init: no interaction */
    return self;
}
static void *image_view_init(void *self, void *sel) {
    return image_view_init_with_frame(self, sel, (InaRect){{0, 0}, {0, 0}});
}
static void *image_view_image(void *self, void *sel) {
    (void)sel; return ((InaUIImageView *)self)->image;
}
static void image_view_set_image(void *self, void *sel, void *image) {
    (void)sel;
    retain_obj(image);
    ((InaUIImageView *)self)->image = image;
}
static void *image_view_init_with_image(void *self, void *sel, void *image) {
    InaSize size = image && ina_is_kind_of(image, &ina_def_UIImage.cls)
        ? image_size(image, NULL) : (InaSize){0, 0};
    image_view_init_with_frame(self, sel,
                               (InaRect){{0, 0}, size});
    image_view_set_image(self, sel, image);
    return self;
}
static const InaHostMethod uiimageview_methods[] = {
    {"initWithFrame:", "@48@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16",
     (void *)image_view_init_with_frame},
    {"init", "@16@0:8", (void *)image_view_init},
    {"initWithImage:", "@24@0:8@16", (void *)image_view_init_with_image},
    {"image", "@16@0:8", (void *)image_view_image},
    {"setImage:", "v24@0:8@16", (void *)image_view_set_image},
};
InaHostClassDef ina_def_UIImageView = {
    .methods = {sizeof(uiimageview_methods) /
                sizeof(uiimageview_methods[0]), uiimageview_methods},
    .class_methods = {0, NULL},
    .name = "UIImageView", .super_name = "UIView",
    .instance_size = sizeof(InaUIImageView),
};

/* ---------- UIViewController ---------- */
static void *vc_view(void *self, void *sel) {
    (void)sel;
    InaUIViewController *vc = self;
    if (!vc->view) {
        void *view = ina_alloc_object(&ina_def_UIView.cls);
        view_init_with_frame(view, NULL, (InaRect){{0, 0}, {440, 956}});
        ((InaUIView *)view)->background_color =
            color_white(&ina_def_UIColor.cls, NULL);
        vc->view = view;
        if (ina_responds(self, "viewDidLoad")) ina_msg0(self, "viewDidLoad");
    }
    return vc->view;
}
static void vc_set_view(void *self, void *sel, void *view) {
    (void)sel;
    retain_obj(view);
    ((InaUIViewController *)self)->view = view;
}
static void *vc_title(void *self, void *sel) {
    (void)sel; return ((InaUIViewController *)self)->title;
}
static void vc_set_title(void *self, void *sel, void *title) {
    (void)sel;
    retain_obj(title);
    ((InaUIViewController *)self)->title = title;
}
static void vc_noop(void *self, void *sel) { (void)self; (void)sel; }
static void *vc_parent(void *self, void *sel) {
    (void)sel; return ((InaUIViewController *)self)->parent;
}
static void *vc_navigation_controller(void *self, void *sel) {
    (void)sel;
    for (void *p = ((InaUIViewController *)self)->parent; p;
         p = ((InaUIViewController *)p)->parent)
        if (ina_is_kind_of(p, &ina_def_UINavigationController.cls)) return p;
    return NULL;
}
static const InaHostMethod uivc_methods[] = {
    {"view", "@16@0:8", (void *)vc_view},
    {"setView:", "v24@0:8@16", (void *)vc_set_view},
    {"title", "@16@0:8", (void *)vc_title},
    {"setTitle:", "v24@0:8@16", (void *)vc_set_title},
    {"viewDidLoad", "v16@0:8", (void *)vc_noop},
    {"viewWillAppear:", "v20@0:8B16", (void *)vc_noop},
    {"viewDidAppear:", "v20@0:8B16", (void *)vc_noop},
    {"viewWillDisappear:", "v20@0:8B16", (void *)vc_noop},
    {"viewDidDisappear:", "v20@0:8B16", (void *)vc_noop},
    {"parentViewController", "@16@0:8", (void *)vc_parent},
    {"navigationController", "@16@0:8", (void *)vc_navigation_controller},
    {"loadView", "v16@0:8", (void *)vc_noop},
};
InaHostClassDef ina_def_UIViewController = {
    .methods = {sizeof(uivc_methods) / sizeof(uivc_methods[0]), uivc_methods},
    .class_methods = {0, NULL},
    .name = "UIViewController", .super_name = "UIResponder",
    .instance_size = sizeof(InaUIViewController),
};

/* ---------- UINavigationController ----------
   Stack of view controllers; only the top view is in the hierarchy,
   sized to the navigation controller's view. No navigation bar is
   rendered (navigationBarHidden is stored only) and push/pop are
   immediate regardless of animated. */
static void **all_nav_controllers;
static long all_nav_count, all_nav_cap;
static void nav_registry_add(void *nav) {
    for (long i = 0; i < all_nav_count; i++)
        if (all_nav_controllers[i] == nav) return;
    if (all_nav_count == all_nav_cap) {
        all_nav_cap = all_nav_cap ? all_nav_cap * 2 : 4;
        all_nav_controllers = realloc(all_nav_controllers,
                                      sizeof(void *) * (size_t)all_nav_cap);
    }
    retain_obj(nav);
    all_nav_controllers[all_nav_count++] = nav;
}
static void *nav_top(InaUINavigationController *nav) {
    return nav->stack_count ? nav->stack[nav->stack_count - 1] : NULL;
}
static int nav_stack_contains(InaUINavigationController *nav, void *vc) {
    for (long i = 0; i < nav->stack_count; i++)
        if (nav->stack[i] == vc) return 1;
    return 0;
}
static void nav_stack_append(void *self, void *vc) {
    InaUINavigationController *nav = self;
    if (nav->stack_count == nav->stack_cap) {
        nav->stack_cap = nav->stack_cap ? nav->stack_cap * 2 : 4;
        nav->stack = realloc(nav->stack,
                             sizeof(void *) * (size_t)nav->stack_cap);
    }
    retain_obj(vc);
    nav->stack[nav->stack_count++] = vc;
    ((InaUIViewController *)vc)->parent = self;
}
static void nav_install_top(void *self) {
    InaUINavigationController *nav = self;
    nav_registry_add(self);
    void *nav_view = nav->vc.view;
    if (!nav_view) return; /* not loaded yet; viewDidLoad installs */
    void *top = nav_top(nav);
    for (long i = 0; i < nav->stack_count; i++) {
        void *vc = nav->stack[i];
        if (vc == top) continue;
        void *view = ((InaUIViewController *)vc)->view;
        if (view && ((InaUIView *)view)->superview == nav_view)
            view_remove_from_superview(view, NULL);
    }
    if (!top) return;
    void *top_view = ina_msg0(top, "view"); /* loads it if needed */
    if (!top_view) return;
    InaUIView *nv = nav_view;
    InaSize size = nv->bounds.size.width > 0 && nv->bounds.size.height > 0
        ? nv->bounds.size : nv->frame.size;
    InaRect want = {{0, 0}, size};
    InaRect cur = ((InaUIView *)top_view)->frame;
    if (cur.origin.x != want.origin.x || cur.origin.y != want.origin.y ||
        cur.size.width != want.size.width ||
        cur.size.height != want.size.height)
        view_set_frame(top_view, NULL, want);
    if (((InaUIView *)top_view)->superview != nav_view)
        view_add_subview(nav_view, NULL, top_view);
}
static void sync_navigation_controllers(void) {
    static int in_progress;
    if (in_progress) return;
    in_progress = 1;
    for (long i = 0; i < all_nav_count; i++)
        nav_install_top(all_nav_controllers[i]);
    in_progress = 0;
}
static void vc_call_bool(void *vc, const char *sel, int arg) {
    if (vc && ina_responds(vc, sel))
        ina_msg1(vc, sel, (void *)(uintptr_t)arg);
}
static void nav_transition(void *self, void *old_top, void *new_top,
                           int animated) {
    InaUINavigationController *nav = self;
    int loaded = nav->vc.view != NULL;
    int changed = old_top != new_top;
    if (loaded && changed && new_top) ina_msg0(new_top, "view");
    if (loaded && changed) {
        vc_call_bool(old_top, "viewWillDisappear:", animated);
        vc_call_bool(new_top, "viewWillAppear:", animated);
        if (old_top) {
            void *old_view = ((InaUIViewController *)old_top)->view;
            if (old_view &&
                ((InaUIView *)old_view)->superview == nav->vc.view)
                view_remove_from_superview(old_view, NULL);
        }
    }
    nav_install_top(self);
    if (loaded && changed) {
        vc_call_bool(new_top, "viewDidAppear:", animated);
        vc_call_bool(old_top, "viewDidDisappear:", animated);
    }
}
static void *nav_init(void *self, void *sel) {
    (void)sel;
    nav_registry_add(self);
    return self;
}
static void *nav_init_with_root(void *self, void *sel, void *root) {
    (void)sel;
    nav_registry_add(self);
    if (root) nav_stack_append(self, root);
    return self;
}
static void nav_view_did_load(void *self, void *sel) {
    (void)sel;
    nav_install_top(self);
}
static void nav_push(void *self, void *sel, void *vc, int animated) {
    (void)sel;
    if (!vc) return;
    InaUINavigationController *nav = self;
    if (nav_stack_contains(nav, vc)) return;
    void *old_top = nav_top(nav);
    nav_stack_append(self, vc);
    nav_transition(self, old_top, vc, animated);
}
static void *nav_pop(void *self, void *sel, int animated) {
    (void)sel;
    InaUINavigationController *nav = self;
    if (nav->stack_count <= 1) return NULL; /* root stays */
    void *popped = nav_top(nav);
    nav->stack_count--;
    ((InaUIViewController *)popped)->parent = NULL;
    nav_transition(self, popped, nav_top(nav), animated);
    return popped;
}
static void *nav_pop_to_root(void *self, void *sel, int animated) {
    (void)sel;
    InaUINavigationController *nav = self;
    if (nav->stack_count <= 1) return ina_nsarray_new(NULL, 0);
    void *old_top = nav_top(nav);
    long n = nav->stack_count - 1;
    void **popped = malloc(sizeof(void *) * (size_t)n);
    for (long i = 0; i < n; i++) {
        popped[i] = nav->stack[i + 1];
        ((InaUIViewController *)popped[i])->parent = NULL;
    }
    nav->stack_count = 1;
    nav_transition(self, old_top, nav_top(nav), animated);
    void *array = ina_nsarray_new(popped, n);
    free(popped);
    return array;
}
static void nav_set_view_controllers_animated(void *self, void *sel,
                                              void *array, int animated) {
    (void)sel;
    InaUINavigationController *nav = self;
    void *old_top = nav_top(nav);
    long n = array_count(array);
    void **items = malloc(sizeof(void *) * (size_t)(n > 0 ? n : 1));
    for (long i = 0; i < n; i++) items[i] = array_at(array, i);
    for (long i = 0; i < nav->stack_count; i++) {
        void *vc = nav->stack[i];
        int kept = 0;
        for (long j = 0; j < n; j++)
            if (items[j] == vc) kept = 1;
        if (!kept) {
            ((InaUIViewController *)vc)->parent = NULL;
            void *view = ((InaUIViewController *)vc)->view;
            if (view && nav->vc.view &&
                ((InaUIView *)view)->superview == nav->vc.view)
                view_remove_from_superview(view, NULL);
        }
    }
    nav->stack_count = 0;
    for (long i = 0; i < n; i++)
        if (items[i]) nav_stack_append(self, items[i]);
    free(items);
    nav_transition(self, old_top, nav_top(nav), animated);
}
static void nav_set_view_controllers(void *self, void *sel, void *array) {
    nav_set_view_controllers_animated(self, sel, array, 0);
}
static void *nav_top_vc(void *self, void *sel) {
    (void)sel; return nav_top(self);
}
static void *nav_view_controllers(void *self, void *sel) {
    (void)sel;
    InaUINavigationController *nav = self;
    return ina_nsarray_new(nav->stack, nav->stack_count);
}
static int nav_bar_hidden(void *self, void *sel) {
    (void)sel; return ((InaUINavigationController *)self)->navigation_bar_hidden;
}
static void nav_set_bar_hidden(void *self, void *sel, int hidden) {
    (void)sel;
    ((InaUINavigationController *)self)->navigation_bar_hidden = hidden;
}
static const InaHostMethod uinavigationcontroller_methods[] = {
    {"init", "@16@0:8", (void *)nav_init},
    {"initWithRootViewController:", "@24@0:8@16",
     (void *)nav_init_with_root},
    {"viewDidLoad", "v16@0:8", (void *)nav_view_did_load},
    {"pushViewController:animated:", "v28@0:8@16B24", (void *)nav_push},
    {"popViewControllerAnimated:", "@20@0:8B16", (void *)nav_pop},
    {"popToRootViewControllerAnimated:", "@20@0:8B16",
     (void *)nav_pop_to_root},
    {"topViewController", "@16@0:8", (void *)nav_top_vc},
    {"visibleViewController", "@16@0:8", (void *)nav_top_vc},
    {"viewControllers", "@16@0:8", (void *)nav_view_controllers},
    {"setViewControllers:", "v24@0:8@16",
     (void *)nav_set_view_controllers},
    {"setViewControllers:animated:", "v28@0:8@16B24",
     (void *)nav_set_view_controllers_animated},
    {"isNavigationBarHidden", "B16@0:8", (void *)nav_bar_hidden},
    {"navigationBarHidden", "B16@0:8", (void *)nav_bar_hidden},
    {"setNavigationBarHidden:", "v20@0:8B16", (void *)nav_set_bar_hidden},
};
InaHostClassDef ina_def_UINavigationController = {
    .methods = {sizeof(uinavigationcontroller_methods) /
                sizeof(uinavigationcontroller_methods[0]),
                uinavigationcontroller_methods},
    .class_methods = {0, NULL},
    .name = "UINavigationController", .super_name = "UIViewController",
    .instance_size = sizeof(InaUINavigationController),
};

/* ---------- UIWindow / UIApplication ---------- */
static void *window_root_vc(void *self, void *sel) {
    (void)sel; return ((InaUIWindow *)self)->root_vc;
}
static void window_set_root_vc(void *self, void *sel, void *vc) {
    (void)sel;
    InaUIWindow *w = self;
    retain_obj(vc);
    w->root_vc = vc;
    void *view = vc ? ina_msg0(vc, "view") : NULL;
    if (view) {
        view_set_frame(view, NULL, w->view.frame.size.width > 0
            ? (InaRect){{0, 0}, w->view.frame.size}
            : (InaRect){{0, 0}, {440, 956}});
        view_add_subview(self, NULL, view);
    }
    sync_navigation_controllers(); /* root may be a navigation controller */
}
static void window_make_key_and_visible(void *self, void *sel) {
    (void)sel;
    InaUIWindow *w = self;
    w->is_key = 1;
    w->view.hidden = 0;
    void *app = ina_msg0(&ina_def_UIApplication.cls, "sharedApplication");
    if (app) ((InaUIApplication *)app)->key_window = self;
}
static int window_is_key(void *self, void *sel) {
    (void)sel; return ((InaUIWindow *)self)->is_key;
}
static const InaHostMethod uiwindow_methods[] = {
    {"rootViewController", "@16@0:8", (void *)window_root_vc},
    {"setRootViewController:", "v24@0:8@16", (void *)window_set_root_vc},
    {"makeKeyAndVisible", "v16@0:8", (void *)window_make_key_and_visible},
    {"isKeyWindow", "B16@0:8", (void *)window_is_key},
};
InaHostClassDef ina_def_UIWindow = {
    .methods = {4, uiwindow_methods},
    .class_methods = {0, NULL},
    .name = "UIWindow", .super_name = "UIView", .instance_size = sizeof(InaUIWindow),
};

static void *shared_app;
static void *app_shared(InaClass *cls, void *sel) {
    (void)sel;
    if (!shared_app) shared_app = ina_alloc_object(cls);
    return shared_app;
}
static void *app_delegate(void *self, void *sel) {
    (void)sel; return ((InaUIApplication *)self)->delegate;
}
static void app_set_delegate(void *self, void *sel, void *delegate) {
    (void)sel; ((InaUIApplication *)self)->delegate = delegate;
}
static void *app_key_window(void *self, void *sel) {
    (void)sel; return ((InaUIApplication *)self)->key_window;
}
static const InaHostMethod uiapp_methods[] = {
    {"delegate", "@16@0:8", (void *)app_delegate},
    {"setDelegate:", "v24@0:8@16", (void *)app_set_delegate},
    {"keyWindow", "@16@0:8", (void *)app_key_window},
};
static const InaHostMethod uiapp_class_methods[] = {
    {"sharedApplication", "@16@0:8", (void *)app_shared},
};
InaHostClassDef ina_def_UIApplication = {
    .methods = {3, uiapp_methods},
    .class_methods = {1, uiapp_class_methods},
    .name = "UIApplication", .super_name = "UIResponder",
    .instance_size = sizeof(InaUIApplication),
};


/* ---------- swarm2: SideStore missing ObjC classes (clean-room) ----------
   Public API surface only; behaviour is ours and deliberately basic:
   alloc/init/description are inherited (NSObject/UIView/UIViewController),
   properties are stored in a side table keyed by object pointer (no
   instance-layout assumptions), a few factories/getters do the obvious
   thing, everything else is a safe no-op / nil / empty collection.
   This is NOT full UIKit/Foundation behaviour: no collection/table cell
   reuse pool beyond registered-class allocation, no layout/animation/
   gesture recognition, no timer/display-link firing, no storyboard/nib
   instantiation, no CoreData migration, no network services. */
typedef struct { void *isa; void *slots[15]; } InaSw2Obj;
typedef struct {
    void *obj; void *v[8]; long l[8]; double d[8];
} InaSw2Entry;
#define INA_SW2_ENTRIES 2048
static InaSw2Entry ina_sw2_table[INA_SW2_ENTRIES];
static InaSw2Entry *sw2_entry(void *obj, int create) {
    if (!obj) return NULL;
    unsigned h = (unsigned)(((uintptr_t)obj >> 4) * 2654435761u) &
                 (INA_SW2_ENTRIES - 1);
    for (int i = 0; i < INA_SW2_ENTRIES; i++) {
        InaSw2Entry *e = &ina_sw2_table[(h + i) & (INA_SW2_ENTRIES - 1)];
        if (e->obj == obj) return e;
        if (!e->obj) {
            if (!create) return NULL;
            e->obj = obj;
            return e;
        }
    }
    return NULL; /* table full: property storage degrades to no-op */
}
static void sw2_store(void *obj, int idx, void *val) {
    InaSw2Entry *e = sw2_entry(obj, 1);
    if (e) e->v[idx] = val;
}
static void *sw2_load(void *obj, int idx) {
    InaSw2Entry *e = sw2_entry(obj, 0);
    return e ? e->v[idx] : NULL;
}
static void sw2_store_l(void *obj, int idx, long val) {
    InaSw2Entry *e = sw2_entry(obj, 1);
    if (e) e->l[idx] = val;
}
static long sw2_load_l(void *obj, int idx) {
    InaSw2Entry *e = sw2_entry(obj, 0);
    return e ? e->l[idx] : 0;
}
static void sw2_store_d(void *obj, int idx, double val) {
    InaSw2Entry *e = sw2_entry(obj, 1);
    if (e) e->d[idx] = val;
}
static double sw2_load_d(void *obj, int idx) {
    InaSw2Entry *e = sw2_entry(obj, 0);
    return e ? e->d[idx] : 0;
}
static void *sw2_msg1(void *obj, const char *sel, void *arg) {
    if (!obj) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    return imp ? ((void *(*)(void *, void *, void *))imp)(obj, (void *)sel, arg)
               : NULL;
}
static void *sw2_new_of(InaClass *cls) {
    void *obj = ina_alloc_object(cls);
    if (!obj) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(cls, "init");
    if (imp) imp(obj, (void *)"init");
    return obj;
}
static void *sw2_mut_array(void *obj, int idx) {
    void *arr = sw2_load(obj, idx);
    if (!arr) {
        InaClass *cls = ina_class_named("NSMutableArray");
        arr = cls ? sw2_new_of(cls) : NULL;
        sw2_store(obj, idx, arr);
    }
    return arr;
}
static void *sw2_mut_dict(void *obj, int idx) {
    void *dict = sw2_load(obj, idx);
    if (!dict) {
        InaClass *cls = ina_class_named("NSMutableDictionary");
        dict = cls ? sw2_new_of(cls) : NULL;
        sw2_store(obj, idx, dict);
    }
    return dict;
}
static void sw2_append(void *obj, int idx, void *val) {
    if (val) sw2_msg1(sw2_mut_array(obj, idx), "addObject:", val);
}
/* generic IMPs */
static void sw2_noop(void *s, void *sel) { (void)s; (void)sel; }
static void sw2_noop1(void *s, void *sel, void *a) { (void)s; (void)sel; (void)a; }
static void sw2_noop2(void *s, void *sel, void *a, void *b) {
    (void)s; (void)sel; (void)a; (void)b;
}
static void sw2_noop3(void *s, void *sel, void *a, void *b, void *c) {
    (void)s; (void)sel; (void)a; (void)b; (void)c;
}
static void *sw2_ret_self(void *s, void *sel) { (void)sel; return s; }
static void *sw2_ret_nil(void *s, void *sel) { (void)s; (void)sel; return NULL; }
static void *sw2_ret_nil1(void *s, void *sel, void *a) {
    (void)s; (void)sel; (void)a; return NULL;
}
static void *sw2_ret_nil2(void *s, void *sel, void *a, void *b) {
    (void)s; (void)sel; (void)a; (void)b; return NULL;
}
static void *sw2_ret_nil3(void *s, void *sel, void *a, void *b, void *c) {
    (void)s; (void)sel; (void)a; (void)b; (void)c; return NULL;
}
static int sw2_ret_true(void *s, void *sel) { (void)s; (void)sel; return 1; }
static int sw2_ret_false(void *s, void *sel) { (void)s; (void)sel; return 0; }
static int sw2_ret_false1(void *s, void *sel, void *a) {
    (void)s; (void)sel; (void)a; return 0;
}
static int sw2_ret_true_err1(void *s, void *sel, void **err) {
    (void)s; (void)sel; if (err) *err = NULL; return 1;
}
static int sw2_ret_false_err1(void *s, void *sel, void **err) {
    (void)s; (void)sel; if (err) *err = NULL; return 0;
}
static int sw2_ret_true_err2(void *s, void *sel, void *a, void **err) {
    (void)s; (void)sel; (void)a; if (err) *err = NULL; return 1;
}
static long sw2_ret_zero(void *s, void *sel) { (void)s; (void)sel; return 0; }
static long sw2_ret_one(void *s, void *sel) { (void)s; (void)sel; return 1; }
static long sw2_ret_zero1(void *s, void *sel, void *a) {
    (void)s; (void)sel; (void)a; return 0;
}
static void *sw2_empty_array(void *s, void *sel) {
    (void)s; (void)sel; return ina_nsarray_new(NULL, 0);
}
static void *sw2_empty_array1(void *s, void *sel, void *a) {
    (void)s; (void)sel; (void)a; return ina_nsarray_new(NULL, 0);
}
static void *sw2_empty_array2(void *s, void *sel, void *a, void *b) {
    (void)s; (void)sel; (void)a; (void)b; return ina_nsarray_new(NULL, 0);
}
static void *sw2_empty_dict(void *s, void *sel) {
    (void)s; (void)sel; return ina_nsdictionary_new(NULL, NULL, 0);
}
static void *sw2_empty_dict2(void *s, void *sel, void *a, void *b) {
    (void)s; (void)sel; (void)a; (void)b;
    return ina_nsdictionary_new(NULL, NULL, 0);
}
static void *sw2_empty_string(void *s, void *sel) {
    (void)s; (void)sel; return ina_nsstring_new("", 0);
}
static void *sw2_empty_string1(void *s, void *sel, void *a) {
    (void)s; (void)sel; (void)a; return ina_nsstring_new("", 0);
}
static void *sw2_copy(void *s, void *sel, void *zone) {
    (void)sel; (void)zone;
    if (s) ina_set_refcount(s, ina_refcount(s) + 1);
    return s;
}
static void *sw2_init_self(void *s, void *sel) { (void)sel; return s; }
static void *sw2_init1(void *s, void *sel, void *a) {
    (void)sel; sw2_store(s, 0, a); return s;
}
static void *sw2_init2(void *s, void *sel, void *a, void *b) {
    (void)sel; sw2_store(s, 0, a); sw2_store(s, 1, b); return s;
}
static void *sw2_init3(void *s, void *sel, void *a, void *b, void *c) {
    (void)sel; sw2_store(s, 0, a); sw2_store(s, 1, b); sw2_store(s, 2, c);
    return s;
}
static void *sw2_init4(void *s, void *sel, void *a, void *b, void *c,
                       void *d) {
    (void)sel; sw2_store(s, 0, a); sw2_store(s, 1, b); sw2_store(s, 2, c);
    sw2_store(s, 3, d); return s;
}
static void *sw2_init_l0(void *s, void *sel, long a) {
    (void)sel; sw2_store_l(s, 0, a); return s;
}
static void *sw2_init_d0(void *s, void *sel, double a) {
    (void)sel; sw2_store_d(s, 0, a); return s;
}
static void *sw2_factory(InaClass *cls, void *sel) {
    (void)sel; return sw2_new_of(cls);
}
static void *sw2_factory1(InaClass *cls, void *sel, void *a) {
    (void)sel; void *o = sw2_new_of(cls); sw2_store(o, 0, a); return o;
}
static void *sw2_factory2(InaClass *cls, void *sel, void *a, void *b) {
    (void)sel; void *o = sw2_new_of(cls);
    sw2_store(o, 0, a); sw2_store(o, 1, b); return o;
}
static void *sw2_factory3(InaClass *cls, void *sel, void *a, void *b,
                          void *c) {
    (void)sel; void *o = sw2_new_of(cls);
    sw2_store(o, 0, a); sw2_store(o, 1, b); sw2_store(o, 2, c); return o;
}
static void *sw2_factory4(InaClass *cls, void *sel, void *a, void *b,
                          void *c, void *d) {
    (void)sel; void *o = sw2_new_of(cls);
    sw2_store(o, 0, a); sw2_store(o, 1, b); sw2_store(o, 2, c);
    sw2_store(o, 3, d); return o;
}
static void *sw2_factory_l0(InaClass *cls, void *sel, long a) {
    (void)sel; void *o = sw2_new_of(cls); sw2_store_l(o, 0, a); return o;
}
static void *sw2_factory_d0(InaClass *cls, void *sel, double a) {
    (void)sel; void *o = sw2_new_of(cls); sw2_store_d(o, 0, a); return o;
}
static void *sw2_arg1(void *s, void *sel, void *a) {
    (void)s; (void)sel; return a;
}
struct InaSw2Block { void *isa; int flags; int reserved;
                     void (*invoke)(void *, ...); };
static void sw2_invoke_void(void *block) {
    struct InaSw2Block *b = block;
    if (b && b->invoke) b->invoke(b);
}
static void sw2_invoke1(void *block, void *a) {
    struct InaSw2Block *b = block;
    if (b && b->invoke) ((void (*)(void *, void *))b->invoke)(b, a);
}

static void *sw2_get0(void *s, void *sel) { (void)sel; return sw2_load(s, 0); }
static __attribute__((unused)) void sw2_set0(void *s, void *sel, void *a) { (void)sel; sw2_store(s, 0, a); }
static __attribute__((unused)) long sw2_lget0(void *s, void *sel) { (void)sel; return sw2_load_l(s, 0); }
static __attribute__((unused)) void sw2_lset0(void *s, void *sel, long a) { (void)sel; sw2_store_l(s, 0, a); }
static __attribute__((unused)) int sw2_bget0(void *s, void *sel) { (void)sel; return sw2_load_l(s, 0) != 0; }
static __attribute__((unused)) void sw2_bset0(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 0, a ? 1 : 0); }
static __attribute__((unused)) int sw2_invget0(void *s, void *sel) { (void)sel; return sw2_load_l(s, 0) == 0; }
static __attribute__((unused)) void sw2_invset0(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 0, a ? 0 : 1); }
static __attribute__((unused)) double sw2_dget0(void *s, void *sel) { (void)sel; return sw2_load_d(s, 0); }
static __attribute__((unused)) void sw2_dset0(void *s, void *sel, double a) { (void)sel; sw2_store_d(s, 0, a); }
static __attribute__((unused)) void sw2_append0(void *s, void *sel, void *a) { (void)sel; sw2_append(s, 0, a); }
static void *sw2_array_get0(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 0); return a ? a : ina_nsarray_new(NULL, 0); }
static __attribute__((unused)) unsigned long sw2_count0(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 0); return a ? (unsigned long)(uintptr_t)sw2_msg1(a, "count", NULL) : 0; }
static void *sw2_get1(void *s, void *sel) { (void)sel; return sw2_load(s, 1); }
static __attribute__((unused)) void sw2_set1(void *s, void *sel, void *a) { (void)sel; sw2_store(s, 1, a); }
static __attribute__((unused)) long sw2_lget1(void *s, void *sel) { (void)sel; return sw2_load_l(s, 1); }
static __attribute__((unused)) void sw2_lset1(void *s, void *sel, long a) { (void)sel; sw2_store_l(s, 1, a); }
static __attribute__((unused)) int sw2_bget1(void *s, void *sel) { (void)sel; return sw2_load_l(s, 1) != 0; }
static __attribute__((unused)) void sw2_bset1(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 1, a ? 1 : 0); }
static __attribute__((unused)) int sw2_invget1(void *s, void *sel) { (void)sel; return sw2_load_l(s, 1) == 0; }
static __attribute__((unused)) void sw2_invset1(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 1, a ? 0 : 1); }
static __attribute__((unused)) double sw2_dget1(void *s, void *sel) { (void)sel; return sw2_load_d(s, 1); }
static __attribute__((unused)) void sw2_dset1(void *s, void *sel, double a) { (void)sel; sw2_store_d(s, 1, a); }
static __attribute__((unused)) void sw2_append1(void *s, void *sel, void *a) { (void)sel; sw2_append(s, 1, a); }
static void *sw2_array_get1(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 1); return a ? a : ina_nsarray_new(NULL, 0); }
static __attribute__((unused)) unsigned long sw2_count1(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 1); return a ? (unsigned long)(uintptr_t)sw2_msg1(a, "count", NULL) : 0; }
static void *sw2_get2(void *s, void *sel) { (void)sel; return sw2_load(s, 2); }
static __attribute__((unused)) void sw2_set2(void *s, void *sel, void *a) { (void)sel; sw2_store(s, 2, a); }
static __attribute__((unused)) long sw2_lget2(void *s, void *sel) { (void)sel; return sw2_load_l(s, 2); }
static __attribute__((unused)) void sw2_lset2(void *s, void *sel, long a) { (void)sel; sw2_store_l(s, 2, a); }
static __attribute__((unused)) int sw2_bget2(void *s, void *sel) { (void)sel; return sw2_load_l(s, 2) != 0; }
static __attribute__((unused)) void sw2_bset2(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 2, a ? 1 : 0); }
static __attribute__((unused)) int sw2_invget2(void *s, void *sel) { (void)sel; return sw2_load_l(s, 2) == 0; }
static __attribute__((unused)) void sw2_invset2(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 2, a ? 0 : 1); }
static __attribute__((unused)) double sw2_dget2(void *s, void *sel) { (void)sel; return sw2_load_d(s, 2); }
static __attribute__((unused)) void sw2_dset2(void *s, void *sel, double a) { (void)sel; sw2_store_d(s, 2, a); }
static __attribute__((unused)) void sw2_append2(void *s, void *sel, void *a) { (void)sel; sw2_append(s, 2, a); }
static void *sw2_array_get2(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 2); return a ? a : ina_nsarray_new(NULL, 0); }
static __attribute__((unused)) unsigned long sw2_count2(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 2); return a ? (unsigned long)(uintptr_t)sw2_msg1(a, "count", NULL) : 0; }
static void *sw2_get3(void *s, void *sel) { (void)sel; return sw2_load(s, 3); }
static __attribute__((unused)) void sw2_set3(void *s, void *sel, void *a) { (void)sel; sw2_store(s, 3, a); }
static __attribute__((unused)) long sw2_lget3(void *s, void *sel) { (void)sel; return sw2_load_l(s, 3); }
static __attribute__((unused)) void sw2_lset3(void *s, void *sel, long a) { (void)sel; sw2_store_l(s, 3, a); }
static __attribute__((unused)) int sw2_bget3(void *s, void *sel) { (void)sel; return sw2_load_l(s, 3) != 0; }
static __attribute__((unused)) void sw2_bset3(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 3, a ? 1 : 0); }
static __attribute__((unused)) int sw2_invget3(void *s, void *sel) { (void)sel; return sw2_load_l(s, 3) == 0; }
static __attribute__((unused)) void sw2_invset3(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 3, a ? 0 : 1); }
static __attribute__((unused)) double sw2_dget3(void *s, void *sel) { (void)sel; return sw2_load_d(s, 3); }
static __attribute__((unused)) void sw2_dset3(void *s, void *sel, double a) { (void)sel; sw2_store_d(s, 3, a); }
static __attribute__((unused)) void sw2_append3(void *s, void *sel, void *a) { (void)sel; sw2_append(s, 3, a); }
static void *sw2_array_get3(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 3); return a ? a : ina_nsarray_new(NULL, 0); }
static __attribute__((unused)) unsigned long sw2_count3(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 3); return a ? (unsigned long)(uintptr_t)sw2_msg1(a, "count", NULL) : 0; }
static void *sw2_get4(void *s, void *sel) { (void)sel; return sw2_load(s, 4); }
static __attribute__((unused)) void sw2_set4(void *s, void *sel, void *a) { (void)sel; sw2_store(s, 4, a); }
static __attribute__((unused)) long sw2_lget4(void *s, void *sel) { (void)sel; return sw2_load_l(s, 4); }
static __attribute__((unused)) void sw2_lset4(void *s, void *sel, long a) { (void)sel; sw2_store_l(s, 4, a); }
static __attribute__((unused)) int sw2_bget4(void *s, void *sel) { (void)sel; return sw2_load_l(s, 4) != 0; }
static __attribute__((unused)) void sw2_bset4(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 4, a ? 1 : 0); }
static __attribute__((unused)) int sw2_invget4(void *s, void *sel) { (void)sel; return sw2_load_l(s, 4) == 0; }
static __attribute__((unused)) void sw2_invset4(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 4, a ? 0 : 1); }
static __attribute__((unused)) double sw2_dget4(void *s, void *sel) { (void)sel; return sw2_load_d(s, 4); }
static __attribute__((unused)) void sw2_dset4(void *s, void *sel, double a) { (void)sel; sw2_store_d(s, 4, a); }
static __attribute__((unused)) void sw2_append4(void *s, void *sel, void *a) { (void)sel; sw2_append(s, 4, a); }
static void *sw2_array_get4(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 4); return a ? a : ina_nsarray_new(NULL, 0); }
static __attribute__((unused)) unsigned long sw2_count4(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 4); return a ? (unsigned long)(uintptr_t)sw2_msg1(a, "count", NULL) : 0; }
static void *sw2_get5(void *s, void *sel) { (void)sel; return sw2_load(s, 5); }
static __attribute__((unused)) void sw2_set5(void *s, void *sel, void *a) { (void)sel; sw2_store(s, 5, a); }
static __attribute__((unused)) long sw2_lget5(void *s, void *sel) { (void)sel; return sw2_load_l(s, 5); }
static __attribute__((unused)) void sw2_lset5(void *s, void *sel, long a) { (void)sel; sw2_store_l(s, 5, a); }
static __attribute__((unused)) int sw2_bget5(void *s, void *sel) { (void)sel; return sw2_load_l(s, 5) != 0; }
static __attribute__((unused)) void sw2_bset5(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 5, a ? 1 : 0); }
static __attribute__((unused)) int sw2_invget5(void *s, void *sel) { (void)sel; return sw2_load_l(s, 5) == 0; }
static __attribute__((unused)) void sw2_invset5(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 5, a ? 0 : 1); }
static __attribute__((unused)) double sw2_dget5(void *s, void *sel) { (void)sel; return sw2_load_d(s, 5); }
static __attribute__((unused)) void sw2_dset5(void *s, void *sel, double a) { (void)sel; sw2_store_d(s, 5, a); }
static __attribute__((unused)) void sw2_append5(void *s, void *sel, void *a) { (void)sel; sw2_append(s, 5, a); }
static void *sw2_array_get5(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 5); return a ? a : ina_nsarray_new(NULL, 0); }
static __attribute__((unused)) unsigned long sw2_count5(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 5); return a ? (unsigned long)(uintptr_t)sw2_msg1(a, "count", NULL) : 0; }
static void *sw2_get6(void *s, void *sel) { (void)sel; return sw2_load(s, 6); }
static __attribute__((unused)) void sw2_set6(void *s, void *sel, void *a) { (void)sel; sw2_store(s, 6, a); }
static __attribute__((unused)) long sw2_lget6(void *s, void *sel) { (void)sel; return sw2_load_l(s, 6); }
static __attribute__((unused)) void sw2_lset6(void *s, void *sel, long a) { (void)sel; sw2_store_l(s, 6, a); }
static __attribute__((unused)) int sw2_bget6(void *s, void *sel) { (void)sel; return sw2_load_l(s, 6) != 0; }
static __attribute__((unused)) void sw2_bset6(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 6, a ? 1 : 0); }
static __attribute__((unused)) int sw2_invget6(void *s, void *sel) { (void)sel; return sw2_load_l(s, 6) == 0; }
static __attribute__((unused)) void sw2_invset6(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 6, a ? 0 : 1); }
static __attribute__((unused)) double sw2_dget6(void *s, void *sel) { (void)sel; return sw2_load_d(s, 6); }
static __attribute__((unused)) void sw2_dset6(void *s, void *sel, double a) { (void)sel; sw2_store_d(s, 6, a); }
static __attribute__((unused)) void sw2_append6(void *s, void *sel, void *a) { (void)sel; sw2_append(s, 6, a); }
static void *sw2_array_get6(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 6); return a ? a : ina_nsarray_new(NULL, 0); }
static __attribute__((unused)) unsigned long sw2_count6(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 6); return a ? (unsigned long)(uintptr_t)sw2_msg1(a, "count", NULL) : 0; }
static void *sw2_get7(void *s, void *sel) { (void)sel; return sw2_load(s, 7); }
static __attribute__((unused)) void sw2_set7(void *s, void *sel, void *a) { (void)sel; sw2_store(s, 7, a); }
static __attribute__((unused)) long sw2_lget7(void *s, void *sel) { (void)sel; return sw2_load_l(s, 7); }
static __attribute__((unused)) void sw2_lset7(void *s, void *sel, long a) { (void)sel; sw2_store_l(s, 7, a); }
static __attribute__((unused)) int sw2_bget7(void *s, void *sel) { (void)sel; return sw2_load_l(s, 7) != 0; }
static __attribute__((unused)) void sw2_bset7(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 7, a ? 1 : 0); }
static __attribute__((unused)) int sw2_invget7(void *s, void *sel) { (void)sel; return sw2_load_l(s, 7) == 0; }
static __attribute__((unused)) void sw2_invset7(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 7, a ? 0 : 1); }
static __attribute__((unused)) double sw2_dget7(void *s, void *sel) { (void)sel; return sw2_load_d(s, 7); }
static __attribute__((unused)) void sw2_dset7(void *s, void *sel, double a) { (void)sel; sw2_store_d(s, 7, a); }
static __attribute__((unused)) void sw2_append7(void *s, void *sel, void *a) { (void)sel; sw2_append(s, 7, a); }
static void *sw2_array_get7(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 7); return a ? a : ina_nsarray_new(NULL, 0); }
static __attribute__((unused)) unsigned long sw2_count7(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 7); return a ? (unsigned long)(uintptr_t)sw2_msg1(a, "count", NULL) : 0; }

extern InaHostClassDef ina_def_UIAlertController, ina_def_UIBarButtonItem, ina_def_UIBarButtonItemAppearance, ina_def_UIBezierPath, ina_def_UIBlurEffect, ina_def_UICollectionReusableView, ina_def_UICollectionView, ina_def_UICollectionViewCell, ina_def_UICollectionViewCompositionalLayout, ina_def_UICollectionViewCompositionalLayoutConfiguration, ina_def_UICollectionViewController, ina_def_UICollectionViewDropProposal, ina_def_UICollectionViewFlowLayout, ina_def_UICollectionViewLayoutInvalidationContext, ina_def_UICollectionViewListCell, ina_def_UIContextualAction, ina_def_UIDeferredMenuElement, ina_def_UIDragItem, ina_def_UIPreviewParameters, ina_def_UIDragPreviewParameters, ina_def_UIFontDescriptor, ina_def_UIImagePickerController, ina_def_UIImageSymbolConfiguration, ina_def_UIMotionEffect, ina_def_UIInterpolatingMotionEffect, ina_def_UIKeyCommand, ina_def_UIMotionEffectGroup, ina_def_UINavigationBar, ina_def_UINavigationBarAppearance, ina_def_UINib, ina_def_UIOpenURLContext, ina_def_UIPanGestureRecognizer, ina_def_UIProgressView, ina_def_UIRefreshControl, ina_def_UIScene, ina_def_UISceneConfiguration, ina_def_UISceneSession, ina_def_UISearchController, ina_def_UISheetPresentationControllerDetent, ina_def_UISpringTimingParameters, ina_def_UIStackView, ina_def_UIStoryboard, ina_def_UIStoryboardSegue, ina_def_UISwipeActionsConfiguration, ina_def_UISwipeGestureRecognizer, ina_def_UITab, ina_def_UITabBarController, ina_def_UITableViewCell, ina_def_UITableViewController, ina_def_UITableViewHeaderFooterView, ina_def_UITapGestureRecognizer, ina_def_UITargetedPreview, ina_def_UITextField, ina_def_UITextView, ina_def_UIVibrancyEffect, ina_def_UIViewPropertyAnimator, ina_def_UIVisualEffectView, ina_def_UIWindowScene;


typedef struct { InaUIView view; void *slots[16]; } InaSw2View;
typedef struct { InaUIControl control; void *slots[16]; } InaSw2Control;
typedef struct { InaUIScrollView scroll; void *slots[16]; } InaSw2Scroll;
typedef struct { InaUIViewController vc; void *slots[16]; } InaSw2VC;
typedef struct { InaUINavigationController nav; void *slots[16]; } InaSw2Nav;
static InaRect sw2_zero_rect(void *s, void *sel) {
    (void)s; (void)sel; return (InaRect){{0, 0}, {0, 0}};
}
static InaPoint sw2_zero_point(void *s, void *sel) {
    (void)s; (void)sel; return (InaPoint){0, 0};
}
static InaPoint sw2_zero_point1(void *s, void *sel, void *a) {
    (void)s; (void)sel; (void)a; return (InaPoint){0, 0};
}
static InaSize sw2_zero_size(void *s, void *sel) {
    (void)s; (void)sel; return (InaSize){0, 0};
}
static void sw2_noop_point(void *s, void *sel, InaPoint p) {
    (void)s; (void)sel; (void)p;
}
static void sw2_noop_size(void *s, void *sel, InaSize z) {
    (void)s; (void)sel; (void)z;
}
static void sw2_noop_rect(void *s, void *sel, InaRect r) {
    (void)s; (void)sel; (void)r;
}
static void *sw2_lazy_subview(void *self, int idx, InaClass *cls) {
    void *v = sw2_load(self, idx);
    if (!v) {
        v = ina_alloc_object(cls);
        view_init_with_frame(v, NULL, (InaRect){{0, 0}, {0, 0}});
        sw2_store(self, idx, v);
        view_add_subview(self, NULL, v);
    }
    return v;
}
static void *sw2_cell_content_view(void *s, void *sel) {
    (void)sel; return sw2_lazy_subview(s, 0, &ina_def_UIView.cls);
}
static void *sw2_cell_text_label(void *s, void *sel) {
    (void)sel; return sw2_lazy_subview(s, 1, &ina_def_UILabel.cls);
}
static void *sw2_cell_detail_label(void *s, void *sel) {
    (void)sel; return sw2_lazy_subview(s, 2, &ina_def_UILabel.cls);
}
static void *sw2_cell_image_view(void *s, void *sel) {
    (void)sel; return sw2_lazy_subview(s, 3, &ina_def_UIImageView.cls);
}
static void *sw2_visual_content_view(void *s, void *sel) {
    (void)sel; return sw2_lazy_subview(s, 1, &ina_def_UIView.cls);
}
static void *sw2_lazy_plain_view(void *self, int idx) {
    void *v = sw2_load(self, idx);
    if (!v) {
        v = ina_alloc_object(&ina_def_UIView.cls);
        view_init_with_frame(v, NULL, (InaRect){{0, 0}, {440, 956}});
        sw2_store(self, idx, v);
    }
    return v;
}
static void *sw2_lazy_plain_view0(void *s, void *sel) {
    (void)sel; return sw2_lazy_plain_view(s, 0);
}
static void *sw2_lazy_plain_view3(void *s, void *sel) {
    (void)sel; return sw2_lazy_plain_view(s, 3);
}
static void *sw2_lazy_collection_view(void *s, void *sel) {
    (void)sel;
    void *v = sw2_load(s, 0);
    if (!v) {
        v = sw2_new_of(&ina_def_UICollectionView.cls);
        sw2_store(s, 0, v);
    }
    return v;
}
static void *sw2_alert_factory(InaClass *cls, void *sel, void *title,
                               void *message, long style) {
    (void)sel;
    void *o = sw2_new_of(cls);
    sw2_msg1(o, "setTitle:", title);
    sw2_store(o, 1, message);
    sw2_store_l(o, 0, style);
    return o;
}
static void *sw2_baritem_title(void *s, void *sel, void *title, long style,
                               void *target, void *action) {
    (void)sel;
    sw2_store(s, 0, title); sw2_store_l(s, 0, style);
    sw2_store(s, 2, target); sw2_store(s, 3, action);
    return s;
}
static void *sw2_baritem_system(void *s, void *sel, long item, void *target,
                                void *action) {
    (void)sel;
    sw2_store_l(s, 0, item); sw2_store(s, 2, target); sw2_store(s, 3, action);
    return s;
}
static void *sw2_bezier_rect(InaClass *cls, void *sel, InaRect r) {
    (void)sel; (void)r; return sw2_new_of(cls);
}
static void *sw2_collection_init(void *s, void *sel, InaRect frame,
                                 void *layout) {
    view_init_with_frame(s, sel, frame);
    sw2_store(s, 2, layout);
    return s;
}
static void sw2_collection_register(void *s, void *sel, void *cls,
                                    void *identifier) {
    (void)sel;
    if (cls && identifier) {
        void *dict = sw2_mut_dict(s, 4);
        InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)dict, "setObject:forKey:");
        if (imp)
            ((void (*)(void *, void *, void *, void *))imp)(
                dict, (void *)"setObject:forKey:", cls, identifier);
    }
}
static void *sw2_collection_dequeue(void *s, void *sel, void *identifier,
                                    void *index_path) {
    (void)sel; (void)index_path;
    void *cls = NULL;
    void *dict = sw2_load(s, 4);
    if (dict && identifier) cls = sw2_msg1(dict, "objectForKey:", identifier);
    if (!cls) cls = &ina_def_UICollectionViewCell.cls;
    return sw2_new_of((InaClass *)cls);
}
static InaSize sw2_flow_item_size(void *s, void *sel) {
    (void)sel; return (InaSize){sw2_load_d(s, 0), sw2_load_d(s, 1)};
}
static void sw2_flow_set_item_size(void *s, void *sel, InaSize z) {
    (void)sel; sw2_store_d(s, 0, z.width); sw2_store_d(s, 1, z.height);
}
static void *sw2_contextual_factory(InaClass *cls, void *sel, long style,
                                    void *title, void *handler) {
    (void)sel;
    void *o = sw2_new_of(cls);
    sw2_store_l(o, 0, style); sw2_store(o, 0, title); sw2_store(o, 3, handler);
    return o;
}
static void *sw2_fontdesc_factory(InaClass *cls, void *sel, void *name,
                                  double size) {
    (void)sel;
    void *o = sw2_new_of(cls);
    sw2_store(o, 0, name); sw2_store_d(o, 0, size);
    return o;
}
static void *sw2_fontdesc_attrs(void *s, void *sel) {
    (void)sel;
    void *a = sw2_load(s, 1);
    return a ? a : ina_nsdictionary_new(NULL, NULL, 0);
}
static void *sw2_gesture_init(void *s, void *sel, void *target, void *action) {
    (void)sel; sw2_store(s, 0, target); sw2_store(s, 1, action); return s;
}
static void sw2_gesture_add(void *s, void *sel, void *target, void *action) {
    (void)sel; sw2_store(s, 0, target); sw2_store(s, 1, action);
}
static void *sw2_interp_init(void *s, void *sel, void *key_path, long type) {
    (void)sel; sw2_store(s, 0, key_path); sw2_store_l(s, 0, type); return s;
}
static void *sw2_keycommand_factory(InaClass *cls, void *sel, void *input,
                                    long flags, void *action) {
    (void)sel;
    void *o = sw2_new_of(cls);
    sw2_store(o, 0, input); sw2_store_l(o, 0, flags); sw2_store(o, 2, action);
    return o;
}
static void *sw2_navbar_top(void *s, void *sel) {
    (void)sel;
    void *items = sw2_load(s, 1);
    return items ? sw2_msg1(items, "lastObject", NULL) : NULL;
}
static void sw2_navbar_push(void *s, void *sel, void *item, int animated) {
    (void)sel; (void)animated; sw2_append(s, 1, item);
}
static void *sw2_navbar_pop(void *s, void *sel, int animated) {
    (void)sel; (void)animated; return sw2_navbar_top(s, NULL);
}
static void sw2_progress_set_animated(void *s, void *sel, double p,
                                      int animated) {
    (void)sel; (void)animated; sw2_store_d(s, 0, p);
}
static void sw2_refresh_begin(void *s, void *sel) {
    (void)sel; sw2_store_l(s, 0, 1);
}
static void sw2_refresh_end(void *s, void *sel) {
    (void)sel; sw2_store_l(s, 0, 0);
}
static void *sw2_init2_store(void *s, void *sel, void *a) {
    (void)sel; sw2_store(s, 2, a); return s;
}
static void *sw2_spring_init(void *s, void *sel, double damping,
                             double response) {
    (void)sel; sw2_store_d(s, 0, damping); sw2_store_d(s, 1, response);
    return s;
}
static void *sw2_spring_init4(void *s, void *sel, double mass,
                              double stiffness, double damping, void *velocity) {
    (void)sel; (void)velocity;
    sw2_store_d(s, 2, mass); sw2_store_d(s, 3, stiffness);
    sw2_store_d(s, 4, damping);
    return s;
}
static void sw2_stack_add(void *s, void *sel, void *view) {
    (void)sel;
    if (!view) return;
    sw2_append(s, 0, view);
    view_add_subview(s, NULL, view);
}
static void *sw2_stack_init(void *s, void *sel, void *views) {
    view_init_with_frame(s, sel, (InaRect){{0, 0}, {0, 0}});
    if (views) {
        long n = (long)(uintptr_t)sw2_msg1(views, "count", NULL);
        for (long i = 0; i < n; i++)
            sw2_stack_add(s, NULL,
                          sw2_msg1(views, "objectAtIndex:", (void *)(uintptr_t)i));
    }
    return s;
}
static void sw2_stack_insert(void *s, void *sel, void *view, long index) {
    (void)index; sw2_stack_add(s, sel, view); /* appended; order not kept */
}
static void sw2_stack_remove(void *s, void *sel, void *view) {
    (void)sel;
    void *arr = sw2_load(s, 0);
    if (arr && view) {
        void *kept = sw2_mut_array(s, 7);
        long n = (long)(uintptr_t)sw2_msg1(arr, "count", NULL);
        for (long i = 0; i < n; i++) {
            void *v = sw2_msg1(arr, "objectAtIndex:", (void *)(uintptr_t)i);
            if (v != view) sw2_msg1(kept, "addObject:", v);
        }
        sw2_store(s, 0, kept);
        sw2_store(s, 7, NULL);
    }
    if (view) sw2_msg1(view, "removeFromSuperview", NULL);
}
static void sw2_tabbar_set_vcs(void *s, void *sel, void *vcs, int animated) {
    (void)sel; (void)animated; sw2_store(s, 0, vcs);
}
static void *sw2_tablecell_init(void *s, void *sel, long style, void *reuse) {
    view_init_with_frame(s, sel, (InaRect){{0, 0}, {0, 0}});
    sw2_store_l(s, 4, style);
    sw2_store(s, 4, reuse);
    return s;
}
static void *sw2_headerfooter_init(void *s, void *sel, void *reuse) {
    view_init_with_frame(s, sel, (InaRect){{0, 0}, {0, 0}});
    sw2_store(s, 3, reuse);
    return s;
}
static int sw2_become_first(void *s, void *sel) {
    (void)sel; sw2_store_l(s, 5, 1); return 1;
}
static int sw2_resign_first(void *s, void *sel) {
    (void)sel; sw2_store_l(s, 5, 0); return 1;
}
static int sw2_textview_has_text(void *s, void *sel) {
    (void)sel;
    void *t = sw2_load(s, 0);
    return t && ina_nsstring_length(t) > 0;
}
static void *sw2_animator_init(void *s, void *sel, double duration, long curve,
                               void *animations) {
    (void)sel;
    sw2_store_d(s, 0, duration); sw2_store_l(s, 2, curve);
    sw2_store(s, 0, animations);
    return s;
}
static void *sw2_animator_init_timing(void *s, void *sel, double duration,
                                      void *timing) {
    (void)sel; sw2_store_d(s, 0, duration); sw2_store(s, 2, timing); return s;
}
static void sw2_animator_start(void *s, void *sel) {
    (void)sel;
    sw2_store_l(s, 0, 1);
    /* no animation engine: run the animations block once, immediately */
    sw2_invoke_void(sw2_load(s, 0));
    sw2_store_l(s, 0, 0);
}
static void sw2_animator_finish(void *s, void *sel, long position) {
    (void)sel; (void)position;
    sw2_store_l(s, 0, 0);
    void *completion = sw2_load(s, 1);
    if (completion) sw2_invoke1(completion, (void *)(uintptr_t)position);
}
static void *sw2_visual_init(void *s, void *sel, void *effect) {
    view_init_with_frame(s, sel, (InaRect){{0, 0}, {0, 0}});
    sw2_store(s, 0, effect);
    return s;
}
static void *sw2_window_scene_screen(void *s, void *sel) {
    (void)s; (void)sel;
    InaIMP imp = (InaIMP)ina_lookup_imp(&ina_def_UIScreen.meta, "mainScreen");
    return imp ? imp(&ina_def_UIScreen.cls, (void *)"mainScreen") : NULL;
}

static const InaHostMethod ina_sw2_UIAlertController_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"message", "@16@0:8", (void *)sw2_get1},
    {"setMessage:", "v24@0:8@16", (void *)sw2_set1},
    {"preferredStyle", "q16@0:8", (void *)sw2_lget0},
    {"setPreferredStyle:", "v24@0:8q16", (void *)sw2_lset0},
    {"actions", "@16@0:8", (void *)sw2_array_get3},
    {"addAction:", "v24@0:8@16", (void *)sw2_append3},
    {"preferredAction", "@16@0:8", (void *)sw2_get4},
    {"setPreferredAction:", "v24@0:8@16", (void *)sw2_set4},
};
static const InaHostMethod ina_sw2_UIAlertController_class_methods[] = {
    {"alertControllerWithTitle:message:preferredStyle:", "@16@0:8", (void *)sw2_alert_factory},
};
InaHostClassDef ina_def_UIAlertController = {
    .methods = {sizeof(ina_sw2_UIAlertController_methods) /
                 sizeof(ina_sw2_UIAlertController_methods[0]), ina_sw2_UIAlertController_methods},
    .class_methods = {sizeof(ina_sw2_UIAlertController_class_methods) / sizeof(ina_sw2_UIAlertController_class_methods[0]), ina_sw2_UIAlertController_class_methods},
    .name = "UIAlertController", .super_name = "UIViewController",
    .instance_size = sizeof(InaSw2VC),
};
static const InaHostMethod ina_sw2_UIBarButtonItem_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"title", "@16@0:8", (void *)sw2_get0},
    {"setTitle:", "v24@0:8@16", (void *)sw2_set0},
    {"image", "@16@0:8", (void *)sw2_get1},
    {"setImage:", "v24@0:8@16", (void *)sw2_set1},
    {"target", "@16@0:8", (void *)sw2_get2},
    {"setTarget:", "v24@0:8@16", (void *)sw2_set2},
    {"action", "@16@0:8", (void *)sw2_get3},
    {"setAction:", "v24@0:8@16", (void *)sw2_set3},
    {"style", "q16@0:8", (void *)sw2_lget0},
    {"setStyle:", "v24@0:8q16", (void *)sw2_lset0},
    {"isEnabled", "B16@0:8", (void *)sw2_invget1},
    {"setEnabled:", "v20@0:8B16", (void *)sw2_invset1},
    {"customView", "@16@0:8", (void *)sw2_get4},
    {"setCustomView:", "v24@0:8@16", (void *)sw2_set4},
    {"tintColor", "@16@0:8", (void *)sw2_get5},
    {"setTintColor:", "v24@0:8@16", (void *)sw2_set5},
    {"initWithTitle:style:target:action:", "@16@0:8", (void *)sw2_baritem_title},
    {"initWithImage:style:target:action:", "@16@0:8", (void *)sw2_baritem_title},
    {"initWithBarButtonSystemItem:target:action:", "@16@0:8", (void *)sw2_baritem_system},
    {"initWithCustomView:", "@24@0:8@16", (void *)sw2_init1},
};
InaHostClassDef ina_def_UIBarButtonItem = {
    .methods = {sizeof(ina_sw2_UIBarButtonItem_methods) /
                 sizeof(ina_sw2_UIBarButtonItem_methods[0]), ina_sw2_UIBarButtonItem_methods},
    .class_methods = {0, NULL},
    .name = "UIBarButtonItem", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIBarButtonItemAppearance_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithStyle:", "@24@0:8q16", (void *)sw2_init_l0},
    {"style", "q16@0:8", (void *)sw2_lget0},
    {"setStyle:", "v24@0:8q16", (void *)sw2_lset0},
    {"normal", "@16@0:8", (void *)sw2_get0},
    {"setNormal:", "v24@0:8@16", (void *)sw2_set0},
    {"highlighted", "@16@0:8", (void *)sw2_get1},
    {"setHighlighted:", "v24@0:8@16", (void *)sw2_set1},
    {"disabled", "@16@0:8", (void *)sw2_get2},
    {"setDisabled:", "v24@0:8@16", (void *)sw2_set2},
    {"focused", "@16@0:8", (void *)sw2_get3},
    {"setFocused:", "v24@0:8@16", (void *)sw2_set3},
};
InaHostClassDef ina_def_UIBarButtonItemAppearance = {
    .methods = {sizeof(ina_sw2_UIBarButtonItemAppearance_methods) /
                 sizeof(ina_sw2_UIBarButtonItemAppearance_methods[0]), ina_sw2_UIBarButtonItemAppearance_methods},
    .class_methods = {0, NULL},
    .name = "UIBarButtonItemAppearance", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIBezierPath_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"moveToPoint:", "@16@0:8", (void *)sw2_noop_point},
    {"addLineToPoint:", "@16@0:8", (void *)sw2_noop_point},
    {"addCurveToPoint:controlPoint1:controlPoint2:", "v40@0:8@16@24@32", (void *)sw2_noop3},
    {"closePath", "v16@0:8", (void *)sw2_noop},
    {"fill", "v16@0:8", (void *)sw2_noop},
    {"stroke", "v16@0:8", (void *)sw2_noop},
    {"removeAllPoints", "v16@0:8", (void *)sw2_noop},
    {"applyTransform:", "v24@0:8@16", (void *)sw2_noop1},
    {"bounds", "{CGRect={CGPoint=dd}{CGSize=dd}}16@0:8", (void *)sw2_zero_rect},
    {"currentPoint", "{CGPoint=dd}16@0:8", (void *)sw2_zero_point},
    {"isEmpty", "B16@0:8", (void *)sw2_ret_true},
    {"lineWidth", "d16@0:8", (void *)sw2_dget0},
    {"setLineWidth:", "v24@0:8d16", (void *)sw2_dset0},
    {"miterLimit", "d16@0:8", (void *)sw2_dget1},
    {"setMiterLimit:", "v24@0:8d16", (void *)sw2_dset1},
    {"flatness", "d16@0:8", (void *)sw2_dget2},
    {"setFlatness:", "v24@0:8d16", (void *)sw2_dset2},
    {"lineCapStyle", "q16@0:8", (void *)sw2_lget0},
    {"setLineCapStyle:", "v24@0:8q16", (void *)sw2_lset0},
    {"lineJoinStyle", "q16@0:8", (void *)sw2_lget1},
    {"setLineJoinStyle:", "v24@0:8q16", (void *)sw2_lset1},
    {"CGPath", "@16@0:8", (void *)sw2_get0},
    {"setCGPath:", "v24@0:8@16", (void *)sw2_set0},
};
static const InaHostMethod ina_sw2_UIBezierPath_class_methods[] = {
    {"bezierPath", "@16@0:8", (void *)sw2_factory},
    {"bezierPathWithRect:", "@16@0:8", (void *)sw2_bezier_rect},
    {"bezierPathWithOvalInRect:", "@16@0:8", (void *)sw2_bezier_rect},
    {"bezierPathWithRoundedRect:cornerRadius:", "@32@0:8@16@24", (void *)sw2_ret_nil2},
};
InaHostClassDef ina_def_UIBezierPath = {
    .methods = {sizeof(ina_sw2_UIBezierPath_methods) /
                 sizeof(ina_sw2_UIBezierPath_methods[0]), ina_sw2_UIBezierPath_methods},
    .class_methods = {sizeof(ina_sw2_UIBezierPath_class_methods) / sizeof(ina_sw2_UIBezierPath_class_methods[0]), ina_sw2_UIBezierPath_class_methods},
    .name = "UIBezierPath", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIBlurEffect_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"style", "q16@0:8", (void *)sw2_lget0},
    {"setStyle:", "v24@0:8q16", (void *)sw2_lset0},
};
static const InaHostMethod ina_sw2_UIBlurEffect_class_methods[] = {
    {"effectWithStyle:", "@24@0:8q16", (void *)sw2_factory_l0},
};
InaHostClassDef ina_def_UIBlurEffect = {
    .methods = {sizeof(ina_sw2_UIBlurEffect_methods) /
                 sizeof(ina_sw2_UIBlurEffect_methods[0]), ina_sw2_UIBlurEffect_methods},
    .class_methods = {sizeof(ina_sw2_UIBlurEffect_class_methods) / sizeof(ina_sw2_UIBlurEffect_class_methods[0]), ina_sw2_UIBlurEffect_class_methods},
    .name = "UIBlurEffect", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UICollectionReusableView_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"prepareForReuse", "v16@0:8", (void *)sw2_noop},
    {"applyLayoutAttributes:", "v24@0:8@16", (void *)sw2_noop1},
};
InaHostClassDef ina_def_UICollectionReusableView = {
    .methods = {sizeof(ina_sw2_UICollectionReusableView_methods) /
                 sizeof(ina_sw2_UICollectionReusableView_methods[0]), ina_sw2_UICollectionReusableView_methods},
    .class_methods = {0, NULL},
    .name = "UICollectionReusableView", .super_name = "UIView",
    .instance_size = sizeof(InaSw2View),
};
static const InaHostMethod ina_sw2_UICollectionView_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"delegate", "@16@0:8", (void *)sw2_get0},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set0},
    {"dataSource", "@16@0:8", (void *)sw2_get1},
    {"setDataSource:", "v24@0:8@16", (void *)sw2_set1},
    {"collectionViewLayout", "@16@0:8", (void *)sw2_get2},
    {"setCollectionViewLayout:", "v24@0:8@16", (void *)sw2_set2},
    {"backgroundView", "@16@0:8", (void *)sw2_get3},
    {"setBackgroundView:", "v24@0:8@16", (void *)sw2_set3},
    {"allowsSelection", "B16@0:8", (void *)sw2_invget1},
    {"setallowsSelection:", "v20@0:8B16", (void *)sw2_invset1},
    {"allowsMultipleSelection", "B16@0:8", (void *)sw2_bget2},
    {"setallowsMultipleSelection:", "v20@0:8B16", (void *)sw2_bset2},
    {"initWithFrame:collectionViewLayout:", "@16@0:8", (void *)sw2_collection_init},
    {"registerClass:forCellWithReuseIdentifier:", "@16@0:8", (void *)sw2_collection_register},
    {"registerNib:forCellWithReuseIdentifier:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"registerClass:forSupplementaryViewOfKind:withReuseIdentifier:", "v40@0:8@16@24@32", (void *)sw2_noop3},
    {"dequeueReusableCellWithReuseIdentifier:forIndexPath:", "@16@0:8", (void *)sw2_collection_dequeue},
    {"dequeueReusableSupplementaryViewOfKind:withReuseIdentifier:forIndexPath:", "@40@0:8@16@24@32", (void *)sw2_ret_nil3},
    {"reloadData", "v16@0:8", (void *)sw2_noop},
    {"reloadSections:", "v24@0:8@16", (void *)sw2_noop1},
    {"performBatchUpdates:completion:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"numberOfSections", "q16@0:8", (void *)sw2_ret_one},
    {"numberOfItemsInSection:", "q24@0:8@16", (void *)sw2_ret_zero1},
    {"cellForItemAtIndexPath:", "@24@0:8@16", (void *)sw2_ret_nil1},
    {"indexPathsForSelectedItems", "@16@0:8", (void *)sw2_empty_array},
    {"selectItemAtIndexPath:animated:scrollPosition:", "v40@0:8@16@24@32", (void *)sw2_noop3},
    {"deselectItemAtIndexPath:animated:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"scrollToItemAtIndexPath:atScrollPosition:animated:", "v40@0:8@16@24@32", (void *)sw2_noop3},
    {"insertItemsAtIndexPaths:", "v24@0:8@16", (void *)sw2_noop1},
    {"deleteItemsAtIndexPaths:", "v24@0:8@16", (void *)sw2_noop1},
    {"moveItemAtIndexPath:toIndexPath:", "v32@0:8@16@24", (void *)sw2_noop2},
};
InaHostClassDef ina_def_UICollectionView = {
    .methods = {sizeof(ina_sw2_UICollectionView_methods) /
                 sizeof(ina_sw2_UICollectionView_methods[0]), ina_sw2_UICollectionView_methods},
    .class_methods = {0, NULL},
    .name = "UICollectionView", .super_name = "UIScrollView",
    .instance_size = sizeof(InaSw2Scroll),
};
static const InaHostMethod ina_sw2_UICollectionViewCell_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"contentView", "@16@0:8", (void *)sw2_cell_content_view},
    {"isSelected", "B16@0:8", (void *)sw2_bget0},
    {"setSelected:", "v20@0:8B16", (void *)sw2_bset0},
    {"isHighlighted", "B16@0:8", (void *)sw2_bget1},
    {"setHighlighted:", "v20@0:8B16", (void *)sw2_bset1},
    {"backgroundView", "@16@0:8", (void *)sw2_get2},
    {"setBackgroundView:", "v24@0:8@16", (void *)sw2_set2},
    {"selectedBackgroundView", "@16@0:8", (void *)sw2_get3},
    {"setSelectedBackgroundView:", "v24@0:8@16", (void *)sw2_set3},
};
InaHostClassDef ina_def_UICollectionViewCell = {
    .methods = {sizeof(ina_sw2_UICollectionViewCell_methods) /
                 sizeof(ina_sw2_UICollectionViewCell_methods[0]), ina_sw2_UICollectionViewCell_methods},
    .class_methods = {0, NULL},
    .name = "UICollectionViewCell", .super_name = "UICollectionReusableView",
    .instance_size = sizeof(InaSw2View),
};
static const InaHostMethod ina_sw2_UICollectionViewCompositionalLayout_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithSection:", "@24@0:8@16", (void *)sw2_init1},
    {"initWithSection:configuration:", "@32@0:8@16@24", (void *)sw2_init2},
    {"section", "@16@0:8", (void *)sw2_get0},
    {"setSection:", "v24@0:8@16", (void *)sw2_set0},
    {"configuration", "@16@0:8", (void *)sw2_get1},
    {"setConfiguration:", "v24@0:8@16", (void *)sw2_set1},
};
InaHostClassDef ina_def_UICollectionViewCompositionalLayout = {
    .methods = {sizeof(ina_sw2_UICollectionViewCompositionalLayout_methods) /
                 sizeof(ina_sw2_UICollectionViewCompositionalLayout_methods[0]), ina_sw2_UICollectionViewCompositionalLayout_methods},
    .class_methods = {0, NULL},
    .name = "UICollectionViewCompositionalLayout", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UICollectionViewCompositionalLayoutConfiguration_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"scrollDirection", "q16@0:8", (void *)sw2_lget0},
    {"setScrollDirection:", "v24@0:8q16", (void *)sw2_lset0},
    {"interSectionSpacing", "d16@0:8", (void *)sw2_dget0},
    {"setInterSectionSpacing:", "v24@0:8d16", (void *)sw2_dset0},
    {"boundarySupplementaryItems", "@16@0:8", (void *)sw2_get0},
    {"setBoundarySupplementaryItems:", "v24@0:8@16", (void *)sw2_set0},
};
InaHostClassDef ina_def_UICollectionViewCompositionalLayoutConfiguration = {
    .methods = {sizeof(ina_sw2_UICollectionViewCompositionalLayoutConfiguration_methods) /
                 sizeof(ina_sw2_UICollectionViewCompositionalLayoutConfiguration_methods[0]), ina_sw2_UICollectionViewCompositionalLayoutConfiguration_methods},
    .class_methods = {0, NULL},
    .name = "UICollectionViewCompositionalLayoutConfiguration", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UICollectionViewController_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"collectionView", "@16@0:8", (void *)sw2_lazy_collection_view},
    {"setCollectionView:", "v24@0:8@16", (void *)sw2_set0},
    {"initWithCollectionViewLayout:", "@24@0:8@16", (void *)sw2_init1},
    {"collectionViewLayout", "@16@0:8", (void *)sw2_get1},
    {"setCollectionViewLayout:", "v24@0:8@16", (void *)sw2_set1},
    {"clearsSelectionOnViewWillAppear", "B16@0:8", (void *)sw2_invget0},
    {"setclearsSelectionOnViewWillAppear:", "v20@0:8B16", (void *)sw2_invset0},
};
InaHostClassDef ina_def_UICollectionViewController = {
    .methods = {sizeof(ina_sw2_UICollectionViewController_methods) /
                 sizeof(ina_sw2_UICollectionViewController_methods[0]), ina_sw2_UICollectionViewController_methods},
    .class_methods = {0, NULL},
    .name = "UICollectionViewController", .super_name = "UIViewController",
    .instance_size = sizeof(InaSw2VC),
};
static const InaHostMethod ina_sw2_UICollectionViewDropProposal_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithDropOperation:", "@24@0:8q16", (void *)sw2_init_l0},
    {"operation", "q16@0:8", (void *)sw2_lget0},
    {"setOperation:", "v24@0:8q16", (void *)sw2_lset0},
    {"intent", "q16@0:8", (void *)sw2_lget1},
    {"setIntent:", "v24@0:8q16", (void *)sw2_lset1},
};
InaHostClassDef ina_def_UICollectionViewDropProposal = {
    .methods = {sizeof(ina_sw2_UICollectionViewDropProposal_methods) /
                 sizeof(ina_sw2_UICollectionViewDropProposal_methods[0]), ina_sw2_UICollectionViewDropProposal_methods},
    .class_methods = {0, NULL},
    .name = "UICollectionViewDropProposal", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UICollectionViewFlowLayout_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"itemSize", "{CGSize=dd}16@0:8", (void *)sw2_flow_item_size},
    {"setItemSize:", "v32@0:8{CGSize=dd}16", (void *)sw2_flow_set_item_size},
    {"headerReferenceSize", "{CGSize=dd}16@0:8", (void *)sw2_zero_size},
    {"setHeaderReferenceSize:", "@16@0:8", (void *)sw2_noop_size},
    {"footerReferenceSize", "{CGSize=dd}16@0:8", (void *)sw2_zero_size},
    {"setFooterReferenceSize:", "@16@0:8", (void *)sw2_noop_size},
    {"sectionInset", "{CGRect={CGPoint=dd}{CGSize=dd}}16@0:8", (void *)sw2_zero_rect},
    {"setSectionInset:", "@16@0:8", (void *)sw2_noop_rect},
    {"minimumLineSpacing", "d16@0:8", (void *)sw2_dget2},
    {"setMinimumLineSpacing:", "v24@0:8d16", (void *)sw2_dset2},
    {"minimumInteritemSpacing", "d16@0:8", (void *)sw2_dget3},
    {"setMinimumInteritemSpacing:", "v24@0:8d16", (void *)sw2_dset3},
    {"scrollDirection", "q16@0:8", (void *)sw2_lget0},
    {"setScrollDirection:", "v24@0:8q16", (void *)sw2_lset0},
    {"sectionHeadersPinToVisibleBounds", "q16@0:8", (void *)sw2_lget1},
    {"setSectionHeadersPinToVisibleBounds:", "v24@0:8q16", (void *)sw2_lset1},
};
InaHostClassDef ina_def_UICollectionViewFlowLayout = {
    .methods = {sizeof(ina_sw2_UICollectionViewFlowLayout_methods) /
                 sizeof(ina_sw2_UICollectionViewFlowLayout_methods[0]), ina_sw2_UICollectionViewFlowLayout_methods},
    .class_methods = {0, NULL},
    .name = "UICollectionViewFlowLayout", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UICollectionViewLayoutInvalidationContext_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"invalidateEverything", "B16@0:8", (void *)sw2_bget0},
    {"setinvalidateEverything:", "v20@0:8B16", (void *)sw2_bset0},
    {"invalidateDataSourceCounts", "B16@0:8", (void *)sw2_bget1},
    {"setinvalidateDataSourceCounts:", "v20@0:8B16", (void *)sw2_bset1},
    {"invalidatedItemIndexPaths", "@16@0:8", (void *)sw2_get0},
    {"setInvalidatedItemIndexPaths:", "v24@0:8@16", (void *)sw2_set0},
};
InaHostClassDef ina_def_UICollectionViewLayoutInvalidationContext = {
    .methods = {sizeof(ina_sw2_UICollectionViewLayoutInvalidationContext_methods) /
                 sizeof(ina_sw2_UICollectionViewLayoutInvalidationContext_methods[0]), ina_sw2_UICollectionViewLayoutInvalidationContext_methods},
    .class_methods = {0, NULL},
    .name = "UICollectionViewLayoutInvalidationContext", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UICollectionViewListCell_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"accessories", "@16@0:8", (void *)sw2_get4},
    {"setAccessories:", "v24@0:8@16", (void *)sw2_set4},
    {"indentationLevel", "q16@0:8", (void *)sw2_lget2},
    {"setIndentationLevel:", "v24@0:8q16", (void *)sw2_lset2},
};
InaHostClassDef ina_def_UICollectionViewListCell = {
    .methods = {sizeof(ina_sw2_UICollectionViewListCell_methods) /
                 sizeof(ina_sw2_UICollectionViewListCell_methods[0]), ina_sw2_UICollectionViewListCell_methods},
    .class_methods = {0, NULL},
    .name = "UICollectionViewListCell", .super_name = "UICollectionViewCell",
    .instance_size = sizeof(InaSw2View),
};
static const InaHostMethod ina_sw2_UIContextualAction_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"style", "q16@0:8", (void *)sw2_lget0},
    {"setStyle:", "v24@0:8q16", (void *)sw2_lset0},
    {"title", "@16@0:8", (void *)sw2_get0},
    {"setTitle:", "v24@0:8@16", (void *)sw2_set0},
    {"backgroundColor", "@16@0:8", (void *)sw2_get1},
    {"setBackgroundColor:", "v24@0:8@16", (void *)sw2_set1},
    {"image", "@16@0:8", (void *)sw2_get2},
    {"setImage:", "v24@0:8@16", (void *)sw2_set2},
    {"handler", "@16@0:8", (void *)sw2_get3},
    {"setHandler:", "v24@0:8@16", (void *)sw2_set3},
};
static const InaHostMethod ina_sw2_UIContextualAction_class_methods[] = {
    {"contextualActionWithStyle:title:handler:", "@16@0:8", (void *)sw2_contextual_factory},
};
InaHostClassDef ina_def_UIContextualAction = {
    .methods = {sizeof(ina_sw2_UIContextualAction_methods) /
                 sizeof(ina_sw2_UIContextualAction_methods[0]), ina_sw2_UIContextualAction_methods},
    .class_methods = {sizeof(ina_sw2_UIContextualAction_class_methods) / sizeof(ina_sw2_UIContextualAction_class_methods[0]), ina_sw2_UIContextualAction_class_methods},
    .name = "UIContextualAction", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIDeferredMenuElement_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"provider", "@16@0:8", (void *)sw2_get0},
    {"setProvider:", "v24@0:8@16", (void *)sw2_set0},
};
static const InaHostMethod ina_sw2_UIDeferredMenuElement_class_methods[] = {
    {"elementWithProvider:", "@24@0:8@16", (void *)sw2_factory1},
    {"elementWithUncachedProvider:", "@24@0:8@16", (void *)sw2_factory1},
};
InaHostClassDef ina_def_UIDeferredMenuElement = {
    .methods = {sizeof(ina_sw2_UIDeferredMenuElement_methods) /
                 sizeof(ina_sw2_UIDeferredMenuElement_methods[0]), ina_sw2_UIDeferredMenuElement_methods},
    .class_methods = {sizeof(ina_sw2_UIDeferredMenuElement_class_methods) / sizeof(ina_sw2_UIDeferredMenuElement_class_methods[0]), ina_sw2_UIDeferredMenuElement_class_methods},
    .name = "UIDeferredMenuElement", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIDragItem_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithItemProvider:", "@24@0:8@16", (void *)sw2_init1},
    {"itemProvider", "@16@0:8", (void *)sw2_get0},
    {"setItemProvider:", "v24@0:8@16", (void *)sw2_set0},
    {"localObject", "@16@0:8", (void *)sw2_get1},
    {"setLocalObject:", "v24@0:8@16", (void *)sw2_set1},
    {"previewProvider", "@16@0:8", (void *)sw2_get2},
    {"setPreviewProvider:", "v24@0:8@16", (void *)sw2_set2},
};
InaHostClassDef ina_def_UIDragItem = {
    .methods = {sizeof(ina_sw2_UIDragItem_methods) /
                 sizeof(ina_sw2_UIDragItem_methods[0]), ina_sw2_UIDragItem_methods},
    .class_methods = {0, NULL},
    .name = "UIDragItem", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIPreviewParameters_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"visiblePath", "@16@0:8", (void *)sw2_get0},
    {"setVisiblePath:", "v24@0:8@16", (void *)sw2_set0},
    {"backgroundColor", "@16@0:8", (void *)sw2_get1},
    {"setBackgroundColor:", "v24@0:8@16", (void *)sw2_set1},
};
InaHostClassDef ina_def_UIPreviewParameters = {
    .methods = {sizeof(ina_sw2_UIPreviewParameters_methods) /
                 sizeof(ina_sw2_UIPreviewParameters_methods[0]), ina_sw2_UIPreviewParameters_methods},
    .class_methods = {0, NULL},
    .name = "UIPreviewParameters", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIDragPreviewParameters_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
};
InaHostClassDef ina_def_UIDragPreviewParameters = {
    .methods = {sizeof(ina_sw2_UIDragPreviewParameters_methods) /
                 sizeof(ina_sw2_UIDragPreviewParameters_methods[0]), ina_sw2_UIDragPreviewParameters_methods},
    .class_methods = {0, NULL},
    .name = "UIDragPreviewParameters", .super_name = "UIPreviewParameters",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIFontDescriptor_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"postscriptName", "@16@0:8", (void *)sw2_get0},
    {"setPostscriptName:", "v24@0:8@16", (void *)sw2_set0},
    {"pointSize", "d16@0:8", (void *)sw2_dget0},
    {"setPointSize:", "v24@0:8d16", (void *)sw2_dset0},
    {"fontAttributes", "@16@0:8", (void *)sw2_fontdesc_attrs},
    {"matchingFontDescriptorWithMandatoryKeys:", "@16@0:8", (void *)sw2_ret_self},
    {"fontDescriptorWithSize:", "@16@0:8", (void *)sw2_ret_self},
    {"fontDescriptorWithSymbolicTraits:", "@16@0:8", (void *)sw2_ret_self},
};
static const InaHostMethod ina_sw2_UIFontDescriptor_class_methods[] = {
    {"fontDescriptorWithName:size:", "@16@0:8", (void *)sw2_fontdesc_factory},
    {"fontDescriptorWithFontAttributes:", "@24@0:8@16", (void *)sw2_factory1},
    {"preferredFontDescriptorWithTextStyle:", "@24@0:8@16", (void *)sw2_factory1},
};
InaHostClassDef ina_def_UIFontDescriptor = {
    .methods = {sizeof(ina_sw2_UIFontDescriptor_methods) /
                 sizeof(ina_sw2_UIFontDescriptor_methods[0]), ina_sw2_UIFontDescriptor_methods},
    .class_methods = {sizeof(ina_sw2_UIFontDescriptor_class_methods) / sizeof(ina_sw2_UIFontDescriptor_class_methods[0]), ina_sw2_UIFontDescriptor_class_methods},
    .name = "UIFontDescriptor", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIImagePickerController_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"delegate", "@16@0:8", (void *)sw2_get0},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set0},
    {"sourceType", "q16@0:8", (void *)sw2_lget0},
    {"setSourceType:", "v24@0:8q16", (void *)sw2_lset0},
    {"mediaTypes", "@16@0:8", (void *)sw2_get1},
    {"setMediaTypes:", "v24@0:8@16", (void *)sw2_set1},
    {"allowsEditing", "B16@0:8", (void *)sw2_bget1},
    {"setallowsEditing:", "v20@0:8B16", (void *)sw2_bset1},
    {"cameraOverlayView", "@16@0:8", (void *)sw2_get2},
    {"setCameraOverlayView:", "v24@0:8@16", (void *)sw2_set2},
};
static const InaHostMethod ina_sw2_UIImagePickerController_class_methods[] = {
    {"isSourceTypeAvailable:", "B24@0:8@16", (void *)sw2_ret_false1},
    {"availableMediaTypesForSourceType:", "@16@0:8", (void *)sw2_empty_array1},
    {"isCameraDeviceAvailable:", "B24@0:8@16", (void *)sw2_ret_false1},
};
InaHostClassDef ina_def_UIImagePickerController = {
    .methods = {sizeof(ina_sw2_UIImagePickerController_methods) /
                 sizeof(ina_sw2_UIImagePickerController_methods[0]), ina_sw2_UIImagePickerController_methods},
    .class_methods = {sizeof(ina_sw2_UIImagePickerController_class_methods) / sizeof(ina_sw2_UIImagePickerController_class_methods[0]), ina_sw2_UIImagePickerController_class_methods},
    .name = "UIImagePickerController", .super_name = "UINavigationController",
    .instance_size = sizeof(InaSw2Nav),
};
static const InaHostMethod ina_sw2_UIImageSymbolConfiguration_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"pointSize", "d16@0:8", (void *)sw2_dget0},
    {"setPointSize:", "v24@0:8d16", (void *)sw2_dset0},
    {"scale", "q16@0:8", (void *)sw2_lget0},
    {"setScale:", "v24@0:8q16", (void *)sw2_lset0},
    {"weight", "q16@0:8", (void *)sw2_lget1},
    {"setWeight:", "v24@0:8q16", (void *)sw2_lset1},
    {"color", "@16@0:8", (void *)sw2_get0},
    {"setColor:", "v24@0:8@16", (void *)sw2_set0},
};
static const InaHostMethod ina_sw2_UIImageSymbolConfiguration_class_methods[] = {
    {"configurationWithPointSize:", "@24@0:8d16", (void *)sw2_factory_d0},
    {"configurationWithScale:", "@24@0:8q16", (void *)sw2_factory_l0},
    {"configurationWithWeight:", "@24@0:8q16", (void *)sw2_factory_l0},
    {"configurationWithHierarchicalColor:", "@24@0:8@16", (void *)sw2_factory1},
    {"configurationWithPaletteColors:", "@24@0:8@16", (void *)sw2_factory1},
    {"configurationPreferringMulticolor", "@16@0:8", (void *)sw2_factory},
};
InaHostClassDef ina_def_UIImageSymbolConfiguration = {
    .methods = {sizeof(ina_sw2_UIImageSymbolConfiguration_methods) /
                 sizeof(ina_sw2_UIImageSymbolConfiguration_methods[0]), ina_sw2_UIImageSymbolConfiguration_methods},
    .class_methods = {sizeof(ina_sw2_UIImageSymbolConfiguration_class_methods) / sizeof(ina_sw2_UIImageSymbolConfiguration_class_methods[0]), ina_sw2_UIImageSymbolConfiguration_class_methods},
    .name = "UIImageSymbolConfiguration", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIMotionEffect_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
};
InaHostClassDef ina_def_UIMotionEffect = {
    .methods = {sizeof(ina_sw2_UIMotionEffect_methods) /
                 sizeof(ina_sw2_UIMotionEffect_methods[0]), ina_sw2_UIMotionEffect_methods},
    .class_methods = {0, NULL},
    .name = "UIMotionEffect", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIInterpolatingMotionEffect_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithKeyPath:type:", "@16@0:8", (void *)sw2_interp_init},
    {"keyPath", "@16@0:8", (void *)sw2_get0},
    {"setKeyPath:", "v24@0:8@16", (void *)sw2_set0},
    {"type", "q16@0:8", (void *)sw2_lget0},
    {"setType:", "v24@0:8q16", (void *)sw2_lset0},
    {"minimumRelativeValue", "d16@0:8", (void *)sw2_dget0},
    {"setMinimumRelativeValue:", "v24@0:8d16", (void *)sw2_dset0},
    {"maximumRelativeValue", "d16@0:8", (void *)sw2_dget1},
    {"setMaximumRelativeValue:", "v24@0:8d16", (void *)sw2_dset1},
};
InaHostClassDef ina_def_UIInterpolatingMotionEffect = {
    .methods = {sizeof(ina_sw2_UIInterpolatingMotionEffect_methods) /
                 sizeof(ina_sw2_UIInterpolatingMotionEffect_methods[0]), ina_sw2_UIInterpolatingMotionEffect_methods},
    .class_methods = {0, NULL},
    .name = "UIInterpolatingMotionEffect", .super_name = "UIMotionEffect",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIKeyCommand_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"input", "@16@0:8", (void *)sw2_get0},
    {"setInput:", "v24@0:8@16", (void *)sw2_set0},
    {"modifierFlags", "q16@0:8", (void *)sw2_lget0},
    {"setModifierFlags:", "v24@0:8q16", (void *)sw2_lset0},
    {"title", "@16@0:8", (void *)sw2_get1},
    {"setTitle:", "v24@0:8@16", (void *)sw2_set1},
    {"action", "@16@0:8", (void *)sw2_get2},
    {"setAction:", "v24@0:8@16", (void *)sw2_set2},
};
static const InaHostMethod ina_sw2_UIKeyCommand_class_methods[] = {
    {"keyCommandWithInput:modifierFlags:action:", "@16@0:8", (void *)sw2_keycommand_factory},
    {"keyCommandWithTitle:image:action:input:modifierFlags:propertyList:", "@40@0:8@16@24@32", (void *)sw2_ret_nil3},
};
InaHostClassDef ina_def_UIKeyCommand = {
    .methods = {sizeof(ina_sw2_UIKeyCommand_methods) /
                 sizeof(ina_sw2_UIKeyCommand_methods[0]), ina_sw2_UIKeyCommand_methods},
    .class_methods = {sizeof(ina_sw2_UIKeyCommand_class_methods) / sizeof(ina_sw2_UIKeyCommand_class_methods[0]), ina_sw2_UIKeyCommand_class_methods},
    .name = "UIKeyCommand", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIMotionEffectGroup_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithMotionEffects:", "@24@0:8@16", (void *)sw2_init1},
    {"motionEffects", "@16@0:8", (void *)sw2_array_get0},
    {"setMotionEffects:", "v24@0:8@16", (void *)sw2_set0},
};
InaHostClassDef ina_def_UIMotionEffectGroup = {
    .methods = {sizeof(ina_sw2_UIMotionEffectGroup_methods) /
                 sizeof(ina_sw2_UIMotionEffectGroup_methods[0]), ina_sw2_UIMotionEffectGroup_methods},
    .class_methods = {0, NULL},
    .name = "UIMotionEffectGroup", .super_name = "UIMotionEffect",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UINavigationBar_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"delegate", "@16@0:8", (void *)sw2_get0},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set0},
    {"items", "@16@0:8", (void *)sw2_array_get1},
    {"setItems:", "v24@0:8@16", (void *)sw2_set1},
    {"topItem", "@16@0:8", (void *)sw2_navbar_top},
    {"backItem", "@16@0:8", (void *)sw2_ret_nil},
    {"pushNavigationItem:animated:", "@16@0:8", (void *)sw2_navbar_push},
    {"popNavigationItemAnimated:", "@16@0:8", (void *)sw2_navbar_pop},
    {"barTintColor", "@16@0:8", (void *)sw2_get2},
    {"setBarTintColor:", "v24@0:8@16", (void *)sw2_set2},
    {"tintColor", "@16@0:8", (void *)sw2_get3},
    {"setTintColor:", "v24@0:8@16", (void *)sw2_set3},
    {"isTranslucent", "B16@0:8", (void *)sw2_invget0},
    {"setTranslucent:", "v20@0:8B16", (void *)sw2_invset0},
    {"prefersLargeTitles", "B16@0:8", (void *)sw2_bget1},
    {"setprefersLargeTitles:", "v20@0:8B16", (void *)sw2_bset1},
    {"standardAppearance", "@16@0:8", (void *)sw2_get4},
    {"setStandardAppearance:", "v24@0:8@16", (void *)sw2_set4},
    {"scrollEdgeAppearance", "@16@0:8", (void *)sw2_get5},
    {"setScrollEdgeAppearance:", "v24@0:8@16", (void *)sw2_set5},
    {"compactAppearance", "@16@0:8", (void *)sw2_get6},
    {"setCompactAppearance:", "v24@0:8@16", (void *)sw2_set6},
    {"titleTextAttributes", "@16@0:8", (void *)sw2_get7},
    {"setTitleTextAttributes:", "v24@0:8@16", (void *)sw2_set7},
};
InaHostClassDef ina_def_UINavigationBar = {
    .methods = {sizeof(ina_sw2_UINavigationBar_methods) /
                 sizeof(ina_sw2_UINavigationBar_methods[0]), ina_sw2_UINavigationBar_methods},
    .class_methods = {0, NULL},
    .name = "UINavigationBar", .super_name = "UIView",
    .instance_size = sizeof(InaSw2View),
};
static const InaHostMethod ina_sw2_UINavigationBarAppearance_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"configureWithDefaultBackground", "v16@0:8", (void *)sw2_noop},
    {"configureWithOpaqueBackground", "v16@0:8", (void *)sw2_noop},
    {"configureWithTransparentBackground", "v16@0:8", (void *)sw2_noop},
    {"backgroundColor", "@16@0:8", (void *)sw2_get0},
    {"setBackgroundColor:", "v24@0:8@16", (void *)sw2_set0},
    {"titleTextAttributes", "@16@0:8", (void *)sw2_get1},
    {"setTitleTextAttributes:", "v24@0:8@16", (void *)sw2_set1},
    {"shadowColor", "@16@0:8", (void *)sw2_get2},
    {"setShadowColor:", "v24@0:8@16", (void *)sw2_set2},
    {"backgroundEffect", "@16@0:8", (void *)sw2_get3},
    {"setBackgroundEffect:", "v24@0:8@16", (void *)sw2_set3},
    {"buttonAppearance", "@16@0:8", (void *)sw2_get4},
    {"setButtonAppearance:", "v24@0:8@16", (void *)sw2_set4},
};
InaHostClassDef ina_def_UINavigationBarAppearance = {
    .methods = {sizeof(ina_sw2_UINavigationBarAppearance_methods) /
                 sizeof(ina_sw2_UINavigationBarAppearance_methods[0]), ina_sw2_UINavigationBarAppearance_methods},
    .class_methods = {0, NULL},
    .name = "UINavigationBarAppearance", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UINib_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"instantiateWithOwner:options:", "@16@0:8", (void *)sw2_empty_array2},
};
static const InaHostMethod ina_sw2_UINib_class_methods[] = {
    {"nibWithNibName:bundle:", "@32@0:8@16@24", (void *)sw2_factory2},
    {"nibWithData:bundle:", "@32@0:8@16@24", (void *)sw2_factory2},
};
InaHostClassDef ina_def_UINib = {
    .methods = {sizeof(ina_sw2_UINib_methods) /
                 sizeof(ina_sw2_UINib_methods[0]), ina_sw2_UINib_methods},
    .class_methods = {sizeof(ina_sw2_UINib_class_methods) / sizeof(ina_sw2_UINib_class_methods[0]), ina_sw2_UINib_class_methods},
    .name = "UINib", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIOpenURLContext_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"URL", "@16@0:8", (void *)sw2_get0},
    {"setURL:", "v24@0:8@16", (void *)sw2_set0},
    {"options", "@16@0:8", (void *)sw2_get1},
    {"setOptions:", "v24@0:8@16", (void *)sw2_set1},
};
InaHostClassDef ina_def_UIOpenURLContext = {
    .methods = {sizeof(ina_sw2_UIOpenURLContext_methods) /
                 sizeof(ina_sw2_UIOpenURLContext_methods[0]), ina_sw2_UIOpenURLContext_methods},
    .class_methods = {0, NULL},
    .name = "UIOpenURLContext", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIPanGestureRecognizer_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithTarget:action:", "@16@0:8", (void *)sw2_gesture_init},
    {"addTarget:action:", "@16@0:8", (void *)sw2_gesture_add},
    {"removeTarget:action:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"target", "@16@0:8", (void *)sw2_get0},
    {"setTarget:", "v24@0:8@16", (void *)sw2_set0},
    {"action", "@16@0:8", (void *)sw2_get1},
    {"setAction:", "v24@0:8@16", (void *)sw2_set1},
    {"state", "q16@0:8", (void *)sw2_lget0},
    {"setState:", "v24@0:8q16", (void *)sw2_lset0},
    {"isEnabled", "B16@0:8", (void *)sw2_invget1},
    {"setEnabled:", "v20@0:8B16", (void *)sw2_invset1},
    {"view", "@16@0:8", (void *)sw2_get2},
    {"setView:", "v24@0:8@16", (void *)sw2_set2},
    {"delegate", "@16@0:8", (void *)sw2_get3},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set3},
    {"cancelsTouchesInView", "B16@0:8", (void *)sw2_invget2},
    {"setcancelsTouchesInView:", "v20@0:8B16", (void *)sw2_invset2},
    {"locationInView:", "{CGPoint=dd}24@0:8@16", (void *)sw2_zero_point1},
    {"requireGestureRecognizerToFail:", "v24@0:8@16", (void *)sw2_noop1},
    {"translationInView:", "{CGPoint=dd}24@0:8@16", (void *)sw2_zero_point1},
    {"setTranslation:inView:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"velocityInView:", "{CGPoint=dd}24@0:8@16", (void *)sw2_zero_point1},
    {"minimumNumberOfTouches", "q16@0:8", (void *)sw2_lget3},
    {"setMinimumNumberOfTouches:", "v24@0:8q16", (void *)sw2_lset3},
    {"maximumNumberOfTouches", "q16@0:8", (void *)sw2_lget4},
    {"setMaximumNumberOfTouches:", "v24@0:8q16", (void *)sw2_lset4},
};
InaHostClassDef ina_def_UIPanGestureRecognizer = {
    .methods = {sizeof(ina_sw2_UIPanGestureRecognizer_methods) /
                 sizeof(ina_sw2_UIPanGestureRecognizer_methods[0]), ina_sw2_UIPanGestureRecognizer_methods},
    .class_methods = {0, NULL},
    .name = "UIPanGestureRecognizer", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIProgressView_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithProgressViewStyle:", "@24@0:8q16", (void *)sw2_init_l0},
    {"setProgress:animated:", "@16@0:8", (void *)sw2_progress_set_animated},
    {"progress", "d16@0:8", (void *)sw2_dget0},
    {"setProgress:", "v24@0:8d16", (void *)sw2_dset0},
    {"progressViewStyle", "q16@0:8", (void *)sw2_lget0},
    {"setProgressViewStyle:", "v24@0:8q16", (void *)sw2_lset0},
    {"progressTintColor", "@16@0:8", (void *)sw2_get0},
    {"setProgressTintColor:", "v24@0:8@16", (void *)sw2_set0},
    {"trackTintColor", "@16@0:8", (void *)sw2_get1},
    {"setTrackTintColor:", "v24@0:8@16", (void *)sw2_set1},
    {"progressImage", "@16@0:8", (void *)sw2_get2},
    {"setProgressImage:", "v24@0:8@16", (void *)sw2_set2},
    {"trackImage", "@16@0:8", (void *)sw2_get3},
    {"setTrackImage:", "v24@0:8@16", (void *)sw2_set3},
};
InaHostClassDef ina_def_UIProgressView = {
    .methods = {sizeof(ina_sw2_UIProgressView_methods) /
                 sizeof(ina_sw2_UIProgressView_methods[0]), ina_sw2_UIProgressView_methods},
    .class_methods = {0, NULL},
    .name = "UIProgressView", .super_name = "UIView",
    .instance_size = sizeof(InaSw2View),
};
static const InaHostMethod ina_sw2_UIRefreshControl_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"isRefreshing", "B16@0:8", (void *)sw2_bget0},
    {"beginRefreshing", "@16@0:8", (void *)sw2_refresh_begin},
    {"endRefreshing", "@16@0:8", (void *)sw2_refresh_end},
    {"attributedTitle", "@16@0:8", (void *)sw2_get0},
    {"setAttributedTitle:", "v24@0:8@16", (void *)sw2_set0},
    {"tintColor", "@16@0:8", (void *)sw2_get1},
    {"setTintColor:", "v24@0:8@16", (void *)sw2_set1},
};
InaHostClassDef ina_def_UIRefreshControl = {
    .methods = {sizeof(ina_sw2_UIRefreshControl_methods) /
                 sizeof(ina_sw2_UIRefreshControl_methods[0]), ina_sw2_UIRefreshControl_methods},
    .class_methods = {0, NULL},
    .name = "UIRefreshControl", .super_name = "UIControl",
    .instance_size = sizeof(InaSw2Control),
};
static const InaHostMethod ina_sw2_UIScene_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"session", "@16@0:8", (void *)sw2_get0},
    {"setSession:", "v24@0:8@16", (void *)sw2_set0},
    {"delegate", "@16@0:8", (void *)sw2_get1},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set1},
    {"title", "@16@0:8", (void *)sw2_get2},
    {"setTitle:", "v24@0:8@16", (void *)sw2_set2},
    {"subtitle", "@16@0:8", (void *)sw2_get3},
    {"setSubtitle:", "v24@0:8@16", (void *)sw2_set3},
    {"activationState", "q16@0:8", (void *)sw2_lget0},
    {"setActivationState:", "v24@0:8q16", (void *)sw2_lset0},
    {"requestGeometryUpdateWithPreferences:errorHandler:", "v32@0:8@16@24", (void *)sw2_noop2},
};
InaHostClassDef ina_def_UIScene = {
    .methods = {sizeof(ina_sw2_UIScene_methods) /
                 sizeof(ina_sw2_UIScene_methods[0]), ina_sw2_UIScene_methods},
    .class_methods = {0, NULL},
    .name = "UIScene", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UISceneConfiguration_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"name", "@16@0:8", (void *)sw2_get0},
    {"setName:", "v24@0:8@16", (void *)sw2_set0},
    {"sessionRole", "@16@0:8", (void *)sw2_get1},
    {"setSessionRole:", "v24@0:8@16", (void *)sw2_set1},
    {"delegateClass", "@16@0:8", (void *)sw2_get2},
    {"setDelegateClass:", "v24@0:8@16", (void *)sw2_set2},
    {"storyboard", "@16@0:8", (void *)sw2_get3},
    {"setStoryboard:", "v24@0:8@16", (void *)sw2_set3},
    {"sceneClass", "@16@0:8", (void *)sw2_get4},
    {"setSceneClass:", "v24@0:8@16", (void *)sw2_set4},
};
static const InaHostMethod ina_sw2_UISceneConfiguration_class_methods[] = {
    {"configurationWithName:sessionRole:", "@32@0:8@16@24", (void *)sw2_factory2},
};
InaHostClassDef ina_def_UISceneConfiguration = {
    .methods = {sizeof(ina_sw2_UISceneConfiguration_methods) /
                 sizeof(ina_sw2_UISceneConfiguration_methods[0]), ina_sw2_UISceneConfiguration_methods},
    .class_methods = {sizeof(ina_sw2_UISceneConfiguration_class_methods) / sizeof(ina_sw2_UISceneConfiguration_class_methods[0]), ina_sw2_UISceneConfiguration_class_methods},
    .name = "UISceneConfiguration", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UISceneSession_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"role", "@16@0:8", (void *)sw2_get0},
    {"setRole:", "v24@0:8@16", (void *)sw2_set0},
    {"configuration", "@16@0:8", (void *)sw2_get1},
    {"setConfiguration:", "v24@0:8@16", (void *)sw2_set1},
    {"userInfo", "@16@0:8", (void *)sw2_get2},
    {"setUserInfo:", "v24@0:8@16", (void *)sw2_set2},
    {"persistentIdentifier", "@16@0:8", (void *)sw2_get3},
    {"setPersistentIdentifier:", "v24@0:8@16", (void *)sw2_set3},
};
InaHostClassDef ina_def_UISceneSession = {
    .methods = {sizeof(ina_sw2_UISceneSession_methods) /
                 sizeof(ina_sw2_UISceneSession_methods[0]), ina_sw2_UISceneSession_methods},
    .class_methods = {0, NULL},
    .name = "UISceneSession", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UISearchController_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"searchBar", "@16@0:8", (void *)sw2_lazy_plain_view0},
    {"setSearchBar:", "v24@0:8@16", (void *)sw2_set0},
    {"initWithSearchResultsController:", "@16@0:8", (void *)sw2_init2_store},
    {"searchResultsController", "@16@0:8", (void *)sw2_get2},
    {"setSearchResultsController:", "v24@0:8@16", (void *)sw2_set2},
    {"delegate", "@16@0:8", (void *)sw2_get1},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set1},
    {"isActive", "B16@0:8", (void *)sw2_bget0},
    {"setActive:", "v20@0:8B16", (void *)sw2_bset0},
    {"obscuresBackgroundDuringPresentation", "B16@0:8", (void *)sw2_invget1},
    {"setobscuresBackgroundDuringPresentation:", "v20@0:8B16", (void *)sw2_invset1},
    {"hidesNavigationBarDuringPresentation", "B16@0:8", (void *)sw2_invget2},
    {"sethidesNavigationBarDuringPresentation:", "v20@0:8B16", (void *)sw2_invset2},
};
InaHostClassDef ina_def_UISearchController = {
    .methods = {sizeof(ina_sw2_UISearchController_methods) /
                 sizeof(ina_sw2_UISearchController_methods[0]), ina_sw2_UISearchController_methods},
    .class_methods = {0, NULL},
    .name = "UISearchController", .super_name = "UIViewController",
    .instance_size = sizeof(InaSw2VC),
};
static const InaHostMethod ina_sw2_UISheetPresentationControllerDetent_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"identifier", "@16@0:8", (void *)sw2_get0},
    {"setIdentifier:", "v24@0:8@16", (void *)sw2_set0},
};
static const InaHostMethod ina_sw2_UISheetPresentationControllerDetent_class_methods[] = {
    {"mediumDetent", "@16@0:8", (void *)sw2_factory},
    {"largeDetent", "@16@0:8", (void *)sw2_factory},
    {"customDetentWithIdentifier:resolver:", "@32@0:8@16@24", (void *)sw2_factory2},
};
InaHostClassDef ina_def_UISheetPresentationControllerDetent = {
    .methods = {sizeof(ina_sw2_UISheetPresentationControllerDetent_methods) /
                 sizeof(ina_sw2_UISheetPresentationControllerDetent_methods[0]), ina_sw2_UISheetPresentationControllerDetent_methods},
    .class_methods = {sizeof(ina_sw2_UISheetPresentationControllerDetent_class_methods) / sizeof(ina_sw2_UISheetPresentationControllerDetent_class_methods[0]), ina_sw2_UISheetPresentationControllerDetent_class_methods},
    .name = "UISheetPresentationControllerDetent", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UISpringTimingParameters_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithDampingRatio:response:", "@16@0:8", (void *)sw2_spring_init},
    {"initWithMass:stiffness:damping:initialVelocity:", "@16@0:8", (void *)sw2_spring_init4},
    {"dampingRatio", "d16@0:8", (void *)sw2_dget0},
    {"setDampingRatio:", "v24@0:8d16", (void *)sw2_dset0},
    {"response", "d16@0:8", (void *)sw2_dget1},
    {"setResponse:", "v24@0:8d16", (void *)sw2_dset1},
    {"mass", "d16@0:8", (void *)sw2_dget2},
    {"setMass:", "v24@0:8d16", (void *)sw2_dset2},
    {"stiffness", "d16@0:8", (void *)sw2_dget3},
    {"setStiffness:", "v24@0:8d16", (void *)sw2_dset3},
    {"damping", "d16@0:8", (void *)sw2_dget4},
    {"setDamping:", "v24@0:8d16", (void *)sw2_dset4},
};
InaHostClassDef ina_def_UISpringTimingParameters = {
    .methods = {sizeof(ina_sw2_UISpringTimingParameters_methods) /
                 sizeof(ina_sw2_UISpringTimingParameters_methods[0]), ina_sw2_UISpringTimingParameters_methods},
    .class_methods = {0, NULL},
    .name = "UISpringTimingParameters", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIStackView_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithArrangedSubviews:", "@16@0:8", (void *)sw2_stack_init},
    {"arrangedSubviews", "@16@0:8", (void *)sw2_array_get0},
    {"addArrangedSubview:", "@16@0:8", (void *)sw2_stack_add},
    {"insertArrangedSubview:atIndex:", "@16@0:8", (void *)sw2_stack_insert},
    {"removeArrangedSubview:", "@16@0:8", (void *)sw2_stack_remove},
    {"axis", "q16@0:8", (void *)sw2_lget0},
    {"setAxis:", "v24@0:8q16", (void *)sw2_lset0},
    {"alignment", "q16@0:8", (void *)sw2_lget1},
    {"setAlignment:", "v24@0:8q16", (void *)sw2_lset1},
    {"distribution", "q16@0:8", (void *)sw2_lget2},
    {"setDistribution:", "v24@0:8q16", (void *)sw2_lset2},
    {"spacing", "d16@0:8", (void *)sw2_dget0},
    {"setSpacing:", "v24@0:8d16", (void *)sw2_dset0},
    {"isBaselineRelativeArrangement", "B16@0:8", (void *)sw2_bget3},
    {"setBaselineRelativeArrangement:", "v20@0:8B16", (void *)sw2_bset3},
    {"isLayoutMarginsRelativeArrangement", "B16@0:8", (void *)sw2_bget4},
    {"setLayoutMarginsRelativeArrangement:", "v20@0:8B16", (void *)sw2_bset4},
};
InaHostClassDef ina_def_UIStackView = {
    .methods = {sizeof(ina_sw2_UIStackView_methods) /
                 sizeof(ina_sw2_UIStackView_methods[0]), ina_sw2_UIStackView_methods},
    .class_methods = {0, NULL},
    .name = "UIStackView", .super_name = "UIView",
    .instance_size = sizeof(InaSw2View),
};
static const InaHostMethod ina_sw2_UIStoryboard_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"instantiateInitialViewController", "@16@0:8", (void *)sw2_ret_nil},
    {"instantiateViewControllerWithIdentifier:", "@24@0:8@16", (void *)sw2_ret_nil1},
    {"instantiateViewControllerWithIdentifier:creator:", "@32@0:8@16@24", (void *)sw2_ret_nil2},
};
static const InaHostMethod ina_sw2_UIStoryboard_class_methods[] = {
    {"storyboardWithName:bundle:", "@32@0:8@16@24", (void *)sw2_factory2},
};
InaHostClassDef ina_def_UIStoryboard = {
    .methods = {sizeof(ina_sw2_UIStoryboard_methods) /
                 sizeof(ina_sw2_UIStoryboard_methods[0]), ina_sw2_UIStoryboard_methods},
    .class_methods = {sizeof(ina_sw2_UIStoryboard_class_methods) / sizeof(ina_sw2_UIStoryboard_class_methods[0]), ina_sw2_UIStoryboard_class_methods},
    .name = "UIStoryboard", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIStoryboardSegue_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithIdentifier:source:destination:", "@40@0:8@16@24@32", (void *)sw2_init3},
    {"perform", "v16@0:8", (void *)sw2_noop},
    {"identifier", "@16@0:8", (void *)sw2_get0},
    {"setIdentifier:", "v24@0:8@16", (void *)sw2_set0},
    {"source", "@16@0:8", (void *)sw2_get1},
    {"setSource:", "v24@0:8@16", (void *)sw2_set1},
    {"destination", "@16@0:8", (void *)sw2_get2},
    {"setDestination:", "v24@0:8@16", (void *)sw2_set2},
};
InaHostClassDef ina_def_UIStoryboardSegue = {
    .methods = {sizeof(ina_sw2_UIStoryboardSegue_methods) /
                 sizeof(ina_sw2_UIStoryboardSegue_methods[0]), ina_sw2_UIStoryboardSegue_methods},
    .class_methods = {0, NULL},
    .name = "UIStoryboardSegue", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UISwipeActionsConfiguration_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"actions", "@16@0:8", (void *)sw2_array_get0},
    {"setActions:", "v24@0:8@16", (void *)sw2_set0},
    {"performsFirstActionWithFullSwipe", "B16@0:8", (void *)sw2_invget0},
    {"setperformsFirstActionWithFullSwipe:", "v20@0:8B16", (void *)sw2_invset0},
};
static const InaHostMethod ina_sw2_UISwipeActionsConfiguration_class_methods[] = {
    {"configurationWithActions:", "@24@0:8@16", (void *)sw2_factory1},
};
InaHostClassDef ina_def_UISwipeActionsConfiguration = {
    .methods = {sizeof(ina_sw2_UISwipeActionsConfiguration_methods) /
                 sizeof(ina_sw2_UISwipeActionsConfiguration_methods[0]), ina_sw2_UISwipeActionsConfiguration_methods},
    .class_methods = {sizeof(ina_sw2_UISwipeActionsConfiguration_class_methods) / sizeof(ina_sw2_UISwipeActionsConfiguration_class_methods[0]), ina_sw2_UISwipeActionsConfiguration_class_methods},
    .name = "UISwipeActionsConfiguration", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UISwipeGestureRecognizer_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithTarget:action:", "@16@0:8", (void *)sw2_gesture_init},
    {"addTarget:action:", "@16@0:8", (void *)sw2_gesture_add},
    {"removeTarget:action:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"target", "@16@0:8", (void *)sw2_get0},
    {"setTarget:", "v24@0:8@16", (void *)sw2_set0},
    {"action", "@16@0:8", (void *)sw2_get1},
    {"setAction:", "v24@0:8@16", (void *)sw2_set1},
    {"state", "q16@0:8", (void *)sw2_lget0},
    {"setState:", "v24@0:8q16", (void *)sw2_lset0},
    {"isEnabled", "B16@0:8", (void *)sw2_invget1},
    {"setEnabled:", "v20@0:8B16", (void *)sw2_invset1},
    {"view", "@16@0:8", (void *)sw2_get2},
    {"setView:", "v24@0:8@16", (void *)sw2_set2},
    {"delegate", "@16@0:8", (void *)sw2_get3},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set3},
    {"cancelsTouchesInView", "B16@0:8", (void *)sw2_invget2},
    {"setcancelsTouchesInView:", "v20@0:8B16", (void *)sw2_invset2},
    {"locationInView:", "{CGPoint=dd}24@0:8@16", (void *)sw2_zero_point1},
    {"requireGestureRecognizerToFail:", "v24@0:8@16", (void *)sw2_noop1},
    {"direction", "q16@0:8", (void *)sw2_lget3},
    {"setDirection:", "v24@0:8q16", (void *)sw2_lset3},
    {"numberOfTouchesRequired", "q16@0:8", (void *)sw2_lget4},
    {"setNumberOfTouchesRequired:", "v24@0:8q16", (void *)sw2_lset4},
};
InaHostClassDef ina_def_UISwipeGestureRecognizer = {
    .methods = {sizeof(ina_sw2_UISwipeGestureRecognizer_methods) /
                 sizeof(ina_sw2_UISwipeGestureRecognizer_methods[0]), ina_sw2_UISwipeGestureRecognizer_methods},
    .class_methods = {0, NULL},
    .name = "UISwipeGestureRecognizer", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UITab_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"title", "@16@0:8", (void *)sw2_get0},
    {"setTitle:", "v24@0:8@16", (void *)sw2_set0},
    {"image", "@16@0:8", (void *)sw2_get1},
    {"setImage:", "v24@0:8@16", (void *)sw2_set1},
    {"viewController", "@16@0:8", (void *)sw2_get2},
    {"setViewController:", "v24@0:8@16", (void *)sw2_set2},
    {"identifier", "@16@0:8", (void *)sw2_get3},
    {"setIdentifier:", "v24@0:8@16", (void *)sw2_set3},
    {"badgeValue", "@16@0:8", (void *)sw2_get4},
    {"setBadgeValue:", "v24@0:8@16", (void *)sw2_set4},
    {"initWithTitle:image:identifier:viewControllerProvider:", "@48@0:8@16@24@32@40", (void *)sw2_init4},
};
InaHostClassDef ina_def_UITab = {
    .methods = {sizeof(ina_sw2_UITab_methods) /
                 sizeof(ina_sw2_UITab_methods[0]), ina_sw2_UITab_methods},
    .class_methods = {0, NULL},
    .name = "UITab", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UITabBarController_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"viewControllers", "@16@0:8", (void *)sw2_array_get0},
    {"setViewControllers:", "v24@0:8@16", (void *)sw2_set0},
    {"setViewControllers:animated:", "@16@0:8", (void *)sw2_tabbar_set_vcs},
    {"tabBar", "@16@0:8", (void *)sw2_lazy_plain_view3},
    {"selectedViewController", "@16@0:8", (void *)sw2_get1},
    {"setSelectedViewController:", "v24@0:8@16", (void *)sw2_set1},
    {"selectedIndex", "q16@0:8", (void *)sw2_lget0},
    {"setSelectedIndex:", "v24@0:8q16", (void *)sw2_lset0},
    {"delegate", "@16@0:8", (void *)sw2_get2},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set2},
};
InaHostClassDef ina_def_UITabBarController = {
    .methods = {sizeof(ina_sw2_UITabBarController_methods) /
                 sizeof(ina_sw2_UITabBarController_methods[0]), ina_sw2_UITabBarController_methods},
    .class_methods = {0, NULL},
    .name = "UITabBarController", .super_name = "UIViewController",
    .instance_size = sizeof(InaSw2VC),
};
static const InaHostMethod ina_sw2_UITableViewCell_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"contentView", "@16@0:8", (void *)sw2_cell_content_view},
    {"textLabel", "@16@0:8", (void *)sw2_cell_text_label},
    {"detailTextLabel", "@16@0:8", (void *)sw2_cell_detail_label},
    {"imageView", "@16@0:8", (void *)sw2_cell_image_view},
    {"initWithStyle:reuseIdentifier:", "@16@0:8", (void *)sw2_tablecell_init},
    {"prepareForReuse", "v16@0:8", (void *)sw2_noop},
    {"setSelected:animated:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"setHighlighted:animated:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"accessoryType", "q16@0:8", (void *)sw2_lget0},
    {"setAccessoryType:", "v24@0:8q16", (void *)sw2_lset0},
    {"selectionStyle", "q16@0:8", (void *)sw2_lget1},
    {"setSelectionStyle:", "v24@0:8q16", (void *)sw2_lset1},
    {"isSelected", "B16@0:8", (void *)sw2_bget2},
    {"setSelected:", "v20@0:8B16", (void *)sw2_bset2},
    {"isHighlighted", "B16@0:8", (void *)sw2_bget3},
    {"setHighlighted:", "v20@0:8B16", (void *)sw2_bset3},
    {"reuseIdentifier", "@16@0:8", (void *)sw2_get4},
    {"setReuseIdentifier:", "v24@0:8@16", (void *)sw2_set4},
    {"accessoryView", "@16@0:8", (void *)sw2_get5},
    {"setAccessoryView:", "v24@0:8@16", (void *)sw2_set5},
    {"backgroundView", "@16@0:8", (void *)sw2_get6},
    {"setBackgroundView:", "v24@0:8@16", (void *)sw2_set6},
    {"selectedBackgroundView", "@16@0:8", (void *)sw2_get7},
    {"setSelectedBackgroundView:", "v24@0:8@16", (void *)sw2_set7},
};
InaHostClassDef ina_def_UITableViewCell = {
    .methods = {sizeof(ina_sw2_UITableViewCell_methods) /
                 sizeof(ina_sw2_UITableViewCell_methods[0]), ina_sw2_UITableViewCell_methods},
    .class_methods = {0, NULL},
    .name = "UITableViewCell", .super_name = "UIView",
    .instance_size = sizeof(InaSw2View),
};
static const InaHostMethod ina_sw2_UITableViewController_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"tableView", "@16@0:8", (void *)sw2_lazy_plain_view0},
    {"setTableView:", "v24@0:8@16", (void *)sw2_set0},
    {"initWithStyle:", "@24@0:8q16", (void *)sw2_init_l0},
    {"clearsSelectionOnViewWillAppear", "B16@0:8", (void *)sw2_invget0},
    {"setclearsSelectionOnViewWillAppear:", "v20@0:8B16", (void *)sw2_invset0},
    {"refreshControl", "@16@0:8", (void *)sw2_get1},
    {"setRefreshControl:", "v24@0:8@16", (void *)sw2_set1},
};
InaHostClassDef ina_def_UITableViewController = {
    .methods = {sizeof(ina_sw2_UITableViewController_methods) /
                 sizeof(ina_sw2_UITableViewController_methods[0]), ina_sw2_UITableViewController_methods},
    .class_methods = {0, NULL},
    .name = "UITableViewController", .super_name = "UIViewController",
    .instance_size = sizeof(InaSw2VC),
};
static const InaHostMethod ina_sw2_UITableViewHeaderFooterView_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"contentView", "@16@0:8", (void *)sw2_cell_content_view},
    {"textLabel", "@16@0:8", (void *)sw2_cell_text_label},
    {"detailTextLabel", "@16@0:8", (void *)sw2_cell_detail_label},
    {"initWithReuseIdentifier:", "@16@0:8", (void *)sw2_headerfooter_init},
    {"prepareForReuse", "v16@0:8", (void *)sw2_noop},
    {"reuseIdentifier", "@16@0:8", (void *)sw2_get3},
    {"setReuseIdentifier:", "v24@0:8@16", (void *)sw2_set3},
    {"backgroundView", "@16@0:8", (void *)sw2_get4},
    {"setBackgroundView:", "v24@0:8@16", (void *)sw2_set4},
};
InaHostClassDef ina_def_UITableViewHeaderFooterView = {
    .methods = {sizeof(ina_sw2_UITableViewHeaderFooterView_methods) /
                 sizeof(ina_sw2_UITableViewHeaderFooterView_methods[0]), ina_sw2_UITableViewHeaderFooterView_methods},
    .class_methods = {0, NULL},
    .name = "UITableViewHeaderFooterView", .super_name = "UIView",
    .instance_size = sizeof(InaSw2View),
};
static const InaHostMethod ina_sw2_UITapGestureRecognizer_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithTarget:action:", "@16@0:8", (void *)sw2_gesture_init},
    {"addTarget:action:", "@16@0:8", (void *)sw2_gesture_add},
    {"removeTarget:action:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"target", "@16@0:8", (void *)sw2_get0},
    {"setTarget:", "v24@0:8@16", (void *)sw2_set0},
    {"action", "@16@0:8", (void *)sw2_get1},
    {"setAction:", "v24@0:8@16", (void *)sw2_set1},
    {"state", "q16@0:8", (void *)sw2_lget0},
    {"setState:", "v24@0:8q16", (void *)sw2_lset0},
    {"isEnabled", "B16@0:8", (void *)sw2_invget1},
    {"setEnabled:", "v20@0:8B16", (void *)sw2_invset1},
    {"view", "@16@0:8", (void *)sw2_get2},
    {"setView:", "v24@0:8@16", (void *)sw2_set2},
    {"delegate", "@16@0:8", (void *)sw2_get3},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set3},
    {"cancelsTouchesInView", "B16@0:8", (void *)sw2_invget2},
    {"setcancelsTouchesInView:", "v20@0:8B16", (void *)sw2_invset2},
    {"locationInView:", "{CGPoint=dd}24@0:8@16", (void *)sw2_zero_point1},
    {"requireGestureRecognizerToFail:", "v24@0:8@16", (void *)sw2_noop1},
    {"numberOfTapsRequired", "q16@0:8", (void *)sw2_lget3},
    {"setNumberOfTapsRequired:", "v24@0:8q16", (void *)sw2_lset3},
    {"numberOfTouchesRequired", "q16@0:8", (void *)sw2_lget4},
    {"setNumberOfTouchesRequired:", "v24@0:8q16", (void *)sw2_lset4},
};
InaHostClassDef ina_def_UITapGestureRecognizer = {
    .methods = {sizeof(ina_sw2_UITapGestureRecognizer_methods) /
                 sizeof(ina_sw2_UITapGestureRecognizer_methods[0]), ina_sw2_UITapGestureRecognizer_methods},
    .class_methods = {0, NULL},
    .name = "UITapGestureRecognizer", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UITargetedPreview_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithView:", "@24@0:8@16", (void *)sw2_init1},
    {"initWithView:parameters:", "@32@0:8@16@24", (void *)sw2_init2},
    {"size", "{CGSize=dd}16@0:8", (void *)sw2_zero_size},
    {"target", "@16@0:8", (void *)sw2_ret_nil},
    {"view", "@16@0:8", (void *)sw2_get0},
    {"setView:", "v24@0:8@16", (void *)sw2_set0},
    {"parameters", "@16@0:8", (void *)sw2_get1},
    {"setParameters:", "v24@0:8@16", (void *)sw2_set1},
};
InaHostClassDef ina_def_UITargetedPreview = {
    .methods = {sizeof(ina_sw2_UITargetedPreview_methods) /
                 sizeof(ina_sw2_UITargetedPreview_methods[0]), ina_sw2_UITargetedPreview_methods},
    .class_methods = {0, NULL},
    .name = "UITargetedPreview", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UITextField_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"text", "@16@0:8", (void *)sw2_get0},
    {"setText:", "v24@0:8@16", (void *)sw2_set0},
    {"placeholder", "@16@0:8", (void *)sw2_get1},
    {"setPlaceholder:", "v24@0:8@16", (void *)sw2_set1},
    {"delegate", "@16@0:8", (void *)sw2_get2},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set2},
    {"font", "@16@0:8", (void *)sw2_get3},
    {"setFont:", "v24@0:8@16", (void *)sw2_set3},
    {"textColor", "@16@0:8", (void *)sw2_get4},
    {"setTextColor:", "v24@0:8@16", (void *)sw2_set4},
    {"leftView", "@16@0:8", (void *)sw2_get5},
    {"setLeftView:", "v24@0:8@16", (void *)sw2_set5},
    {"rightView", "@16@0:8", (void *)sw2_get6},
    {"setRightView:", "v24@0:8@16", (void *)sw2_set6},
    {"inputView", "@16@0:8", (void *)sw2_get7},
    {"setInputView:", "v24@0:8@16", (void *)sw2_set7},
    {"isSecureTextEntry", "B16@0:8", (void *)sw2_bget0},
    {"setSecureTextEntry:", "v20@0:8B16", (void *)sw2_bset0},
    {"keyboardType", "q16@0:8", (void *)sw2_lget1},
    {"setKeyboardType:", "v24@0:8q16", (void *)sw2_lset1},
    {"returnKeyType", "q16@0:8", (void *)sw2_lget2},
    {"setReturnKeyType:", "v24@0:8q16", (void *)sw2_lset2},
    {"autocapitalizationType", "q16@0:8", (void *)sw2_lget3},
    {"setAutocapitalizationType:", "v24@0:8q16", (void *)sw2_lset3},
    {"textAlignment", "q16@0:8", (void *)sw2_lget4},
    {"setTextAlignment:", "v24@0:8q16", (void *)sw2_lset4},
    {"becomeFirstResponder", "@16@0:8", (void *)sw2_become_first},
    {"resignFirstResponder", "@16@0:8", (void *)sw2_resign_first},
    {"isFirstResponder", "B16@0:8", (void *)sw2_bget5},
};
InaHostClassDef ina_def_UITextField = {
    .methods = {sizeof(ina_sw2_UITextField_methods) /
                 sizeof(ina_sw2_UITextField_methods[0]), ina_sw2_UITextField_methods},
    .class_methods = {0, NULL},
    .name = "UITextField", .super_name = "UIControl",
    .instance_size = sizeof(InaSw2Control),
};
static const InaHostMethod ina_sw2_UITextView_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"text", "@16@0:8", (void *)sw2_get0},
    {"setText:", "v24@0:8@16", (void *)sw2_set0},
    {"attributedText", "@16@0:8", (void *)sw2_get1},
    {"setAttributedText:", "v24@0:8@16", (void *)sw2_set1},
    {"delegate", "@16@0:8", (void *)sw2_get2},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set2},
    {"font", "@16@0:8", (void *)sw2_get3},
    {"setFont:", "v24@0:8@16", (void *)sw2_set3},
    {"textColor", "@16@0:8", (void *)sw2_get4},
    {"setTextColor:", "v24@0:8@16", (void *)sw2_set4},
    {"isEditable", "B16@0:8", (void *)sw2_invget0},
    {"setEditable:", "v20@0:8B16", (void *)sw2_invset0},
    {"isSelectable", "B16@0:8", (void *)sw2_invget1},
    {"setSelectable:", "v20@0:8B16", (void *)sw2_invset1},
    {"keyboardType", "q16@0:8", (void *)sw2_lget2},
    {"setKeyboardType:", "v24@0:8q16", (void *)sw2_lset2},
    {"returnKeyType", "q16@0:8", (void *)sw2_lget3},
    {"setReturnKeyType:", "v24@0:8q16", (void *)sw2_lset3},
    {"becomeFirstResponder", "@16@0:8", (void *)sw2_become_first},
    {"resignFirstResponder", "@16@0:8", (void *)sw2_resign_first},
    {"isFirstResponder", "B16@0:8", (void *)sw2_bget5},
    {"scrollRangeToVisible:", "v24@0:8@16", (void *)sw2_noop1},
    {"hasText", "@16@0:8", (void *)sw2_textview_has_text},
};
InaHostClassDef ina_def_UITextView = {
    .methods = {sizeof(ina_sw2_UITextView_methods) /
                 sizeof(ina_sw2_UITextView_methods[0]), ina_sw2_UITextView_methods},
    .class_methods = {0, NULL},
    .name = "UITextView", .super_name = "UIScrollView",
    .instance_size = sizeof(InaSw2Scroll),
};
static const InaHostMethod ina_sw2_UIVibrancyEffect_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"blurEffect", "@16@0:8", (void *)sw2_get0},
    {"setBlurEffect:", "v24@0:8@16", (void *)sw2_set0},
    {"style", "q16@0:8", (void *)sw2_lget0},
    {"setStyle:", "v24@0:8q16", (void *)sw2_lset0},
};
static const InaHostMethod ina_sw2_UIVibrancyEffect_class_methods[] = {
    {"effectForBlurEffect:", "@24@0:8@16", (void *)sw2_factory1},
    {"effectForBlurEffect:style:", "@32@0:8@16@24", (void *)sw2_factory2},
};
InaHostClassDef ina_def_UIVibrancyEffect = {
    .methods = {sizeof(ina_sw2_UIVibrancyEffect_methods) /
                 sizeof(ina_sw2_UIVibrancyEffect_methods[0]), ina_sw2_UIVibrancyEffect_methods},
    .class_methods = {sizeof(ina_sw2_UIVibrancyEffect_class_methods) / sizeof(ina_sw2_UIVibrancyEffect_class_methods[0]), ina_sw2_UIVibrancyEffect_class_methods},
    .name = "UIVibrancyEffect", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIViewPropertyAnimator_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithDuration:curve:animations:", "@16@0:8", (void *)sw2_animator_init},
    {"initWithDuration:timingParameters:", "@16@0:8", (void *)sw2_animator_init_timing},
    {"startAnimation", "@16@0:8", (void *)sw2_animator_start},
    {"startAnimationAfterDelay:", "@16@0:8", (void *)sw2_animator_start},
    {"pauseAnimation", "v16@0:8", (void *)sw2_noop},
    {"stopAnimation:", "v24@0:8@16", (void *)sw2_noop1},
    {"finishAnimationAtPosition:", "@16@0:8", (void *)sw2_animator_finish},
    {"addAnimations:", "v24@0:8@16", (void *)sw2_set0},
    {"addCompletion:", "v24@0:8@16", (void *)sw2_set1},
    {"duration", "d16@0:8", (void *)sw2_dget0},
    {"setDuration:", "v24@0:8d16", (void *)sw2_dset0},
    {"fractionComplete", "d16@0:8", (void *)sw2_dget1},
    {"setFractionComplete:", "v24@0:8d16", (void *)sw2_dset1},
    {"delay", "d16@0:8", (void *)sw2_dget2},
    {"setDelay:", "v24@0:8d16", (void *)sw2_dset2},
    {"isRunning", "B16@0:8", (void *)sw2_bget0},
    {"setRunning:", "v20@0:8B16", (void *)sw2_bset0},
    {"isReversed", "B16@0:8", (void *)sw2_bget1},
    {"setReversed:", "v20@0:8B16", (void *)sw2_bset1},
    {"state", "q16@0:8", (void *)sw2_lget2},
    {"setState:", "v24@0:8q16", (void *)sw2_lset2},
};
InaHostClassDef ina_def_UIViewPropertyAnimator = {
    .methods = {sizeof(ina_sw2_UIViewPropertyAnimator_methods) /
                 sizeof(ina_sw2_UIViewPropertyAnimator_methods[0]), ina_sw2_UIViewPropertyAnimator_methods},
    .class_methods = {0, NULL},
    .name = "UIViewPropertyAnimator", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_UIVisualEffectView_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithEffect:", "@16@0:8", (void *)sw2_visual_init},
    {"contentView", "@16@0:8", (void *)sw2_visual_content_view},
    {"effect", "@16@0:8", (void *)sw2_get0},
    {"setEffect:", "v24@0:8@16", (void *)sw2_set0},
};
InaHostClassDef ina_def_UIVisualEffectView = {
    .methods = {sizeof(ina_sw2_UIVisualEffectView_methods) /
                 sizeof(ina_sw2_UIVisualEffectView_methods[0]), ina_sw2_UIVisualEffectView_methods},
    .class_methods = {0, NULL},
    .name = "UIVisualEffectView", .super_name = "UIView",
    .instance_size = sizeof(InaSw2View),
};
static const InaHostMethod ina_sw2_UIWindowScene_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"screen", "@16@0:8", (void *)sw2_window_scene_screen},
    {"windows", "@16@0:8", (void *)sw2_empty_array},
    {"keyWindow", "@16@0:8", (void *)sw2_ret_nil},
    {"coordinateSpace", "@16@0:8", (void *)sw2_ret_nil},
    {"statusBarManager", "@16@0:8", (void *)sw2_ret_nil},
    {"interfaceOrientation", "q16@0:8", (void *)sw2_lget1},
    {"setInterfaceOrientation:", "v24@0:8q16", (void *)sw2_lset1},
};
InaHostClassDef ina_def_UIWindowScene = {
    .methods = {sizeof(ina_sw2_UIWindowScene_methods) /
                 sizeof(ina_sw2_UIWindowScene_methods[0]), ina_sw2_UIWindowScene_methods},
    .class_methods = {0, NULL},
    .name = "UIWindowScene", .super_name = "UIScene",
    .instance_size = sizeof(InaSw2Obj),
};

__attribute__((constructor)) static void register_uikit(void) {
    ina_register_host_class(&ina_def_UIResponder);
    ina_register_host_class(&ina_def_UIView);
    ina_register_host_class(&ina_def_UILabel);
    ina_register_host_class(&ina_def_UIControl);
    ina_register_host_class(&ina_def_UIButton);
    ina_register_host_class(&ina_def_UIViewController);
    ina_register_host_class(&ina_def_UIWindow);
    ina_register_host_class(&ina_def_UIApplication);
    ina_register_host_class(&ina_def_UIColor);
    ina_register_host_class(&ina_def_UIFont);
    ina_register_host_class(&ina_def_UIScreen);
    ina_register_host_class(&ina_def_UIScrollView);
    ina_register_host_class(&ina_def_UIImage);
    ina_register_host_class(&ina_def_UIImageView);
    ina_register_host_class(&ina_def_UINavigationController);
    ina_register_host_class(&ina_def_NSLayoutConstraint);
    ina_register_host_class(&ina_def_NSLayoutAnchor);
    ina_register_host_class(&ina_def_NSLayoutXAxisAnchor);
    ina_register_host_class(&ina_def_NSLayoutYAxisAnchor);
    ina_register_host_class(&ina_def_NSLayoutDimension);
    ina_register_host_class(&ina_def_UIAlertController);
    ina_register_host_class(&ina_def_UIBarButtonItem);
    ina_register_host_class(&ina_def_UIBarButtonItemAppearance);
    ina_register_host_class(&ina_def_UIBezierPath);
    ina_register_host_class(&ina_def_UIBlurEffect);
    ina_register_host_class(&ina_def_UICollectionReusableView);
    ina_register_host_class(&ina_def_UICollectionView);
    ina_register_host_class(&ina_def_UICollectionViewCell);
    ina_register_host_class(&ina_def_UICollectionViewCompositionalLayout);
    ina_register_host_class(&ina_def_UICollectionViewCompositionalLayoutConfiguration);
    ina_register_host_class(&ina_def_UICollectionViewController);
    ina_register_host_class(&ina_def_UICollectionViewDropProposal);
    ina_register_host_class(&ina_def_UICollectionViewFlowLayout);
    ina_register_host_class(&ina_def_UICollectionViewLayoutInvalidationContext);
    ina_register_host_class(&ina_def_UICollectionViewListCell);
    ina_register_host_class(&ina_def_UIContextualAction);
    ina_register_host_class(&ina_def_UIDeferredMenuElement);
    ina_register_host_class(&ina_def_UIDragItem);
    ina_register_host_class(&ina_def_UIPreviewParameters);
    ina_register_host_class(&ina_def_UIDragPreviewParameters);
    ina_register_host_class(&ina_def_UIFontDescriptor);
    ina_register_host_class(&ina_def_UIImagePickerController);
    ina_register_host_class(&ina_def_UIImageSymbolConfiguration);
    ina_register_host_class(&ina_def_UIMotionEffect);
    ina_register_host_class(&ina_def_UIInterpolatingMotionEffect);
    ina_register_host_class(&ina_def_UIKeyCommand);
    ina_register_host_class(&ina_def_UIMotionEffectGroup);
    ina_register_host_class(&ina_def_UINavigationBar);
    ina_register_host_class(&ina_def_UINavigationBarAppearance);
    ina_register_host_class(&ina_def_UINib);
    ina_register_host_class(&ina_def_UIOpenURLContext);
    ina_register_host_class(&ina_def_UIPanGestureRecognizer);
    ina_register_host_class(&ina_def_UIProgressView);
    ina_register_host_class(&ina_def_UIRefreshControl);
    ina_register_host_class(&ina_def_UIScene);
    ina_register_host_class(&ina_def_UISceneConfiguration);
    ina_register_host_class(&ina_def_UISceneSession);
    ina_register_host_class(&ina_def_UISearchController);
    ina_register_host_class(&ina_def_UISheetPresentationControllerDetent);
    ina_register_host_class(&ina_def_UISpringTimingParameters);
    ina_register_host_class(&ina_def_UIStackView);
    ina_register_host_class(&ina_def_UIStoryboard);
    ina_register_host_class(&ina_def_UIStoryboardSegue);
    ina_register_host_class(&ina_def_UISwipeActionsConfiguration);
    ina_register_host_class(&ina_def_UISwipeGestureRecognizer);
    ina_register_host_class(&ina_def_UITab);
    ina_register_host_class(&ina_def_UITabBarController);
    ina_register_host_class(&ina_def_UITableViewCell);
    ina_register_host_class(&ina_def_UITableViewController);
    ina_register_host_class(&ina_def_UITableViewHeaderFooterView);
    ina_register_host_class(&ina_def_UITapGestureRecognizer);
    ina_register_host_class(&ina_def_UITargetedPreview);
    ina_register_host_class(&ina_def_UITextField);
    ina_register_host_class(&ina_def_UITextView);
    ina_register_host_class(&ina_def_UIVibrancyEffect);
    ina_register_host_class(&ina_def_UIViewPropertyAnimator);
    ina_register_host_class(&ina_def_UIVisualEffectView);
    ina_register_host_class(&ina_def_UIWindowScene);
    ina_touch_register_classes();
}

/* ---------- rendering ---------- */
static InaRGBA color_to_rgba(void *color, InaRGBA fallback) {
    if (!color) return fallback;
    InaUIColor *c = color;
    return (InaRGBA){c->r, c->g, c->b, c->a};
}
InaRect ina_view_absolute_frame(void *view) {
    InaUIView *v = view;
    InaRect r = v->frame;
    InaUIView *p = v->superview;
    while (p) {
        r.origin.x += p->frame.origin.x;
        r.origin.y += p->frame.origin.y;
        if (is_scroll_view(p)) { /* content is shifted by the offset */
            InaUIScrollView *sv = (InaUIScrollView *)p;
            r.origin.x -= sv->content_offset.x;
            r.origin.y -= sv->content_offset.y;
        }
        p = p->superview;
    }
    return r;
}
static InaRect rect_intersect(InaRect a, InaRect b) {
    double x = a.origin.x > b.origin.x ? a.origin.x : b.origin.x;
    double y = a.origin.y > b.origin.y ? a.origin.y : b.origin.y;
    double mx = a.origin.x + a.size.width < b.origin.x + b.size.width
        ? a.origin.x + a.size.width : b.origin.x + b.size.width;
    double my = a.origin.y + a.size.height < b.origin.y + b.size.height
        ? a.origin.y + a.size.height : b.origin.y + b.size.height;
    if (mx <= x || my <= y) return (InaRect){{x, y}, {0, 0}};
    return (InaRect){{x, y}, {mx - x, my - y}};
}
static int rect_is_empty(InaRect r) {
    return r.size.width <= 0 || r.size.height <= 0;
}
/* nearest-neighbour blit of an InaCGImage into dest, clipped */
static void draw_cgimage(InaCGContext *ctx, InaCGImage *image, InaRect dest,
                         InaRect clip, double alpha) {
    if (!image || !image->pixels || image->width <= 0 || image->height <= 0)
        return;
    if (rect_is_empty(dest)) return;
    InaRect visible = rect_intersect(dest, clip);
    if (rect_is_empty(visible)) return;
    int x0 = (int)floor(visible.origin.x);
    int y0 = (int)floor(visible.origin.y);
    int x1 = (int)ceil(visible.origin.x + visible.size.width);
    int y1 = (int)ceil(visible.origin.y + visible.size.height);
    for (int y = y0; y < y1; y++) {
        if (y < 0 || y >= ctx->height) continue;
        int sy = (int)((y + 0.5 - dest.origin.y) / dest.size.height *
                       image->height);
        if (sy < 0) sy = 0;
        if (sy >= image->height) sy = image->height - 1;
        for (int x = x0; x < x1; x++) {
            if (x < 0 || x >= ctx->width) continue;
            int sx = (int)((x + 0.5 - dest.origin.x) / dest.size.width *
                           image->width);
            if (sx < 0) sx = 0;
            if (sx >= image->width) sx = image->width - 1;
            const unsigned char *src =
                image->pixels + ((size_t)sy * image->width + sx) * 4;
            double a = src[3] / 255.0 * alpha;
            if (a <= 0) continue;
            if (a > 1) a = 1;
            unsigned char *dst =
                ctx->pixels + ((size_t)y * ctx->width + x) * 4;
            dst[0] = (unsigned char)(src[0] * a + dst[0] * (1 - a));
            dst[1] = (unsigned char)(src[1] * a + dst[1] * (1 - a));
            dst[2] = (unsigned char)(src[2] * a + dst[2] * (1 - a));
            dst[3] = 255;
        }
    }
}
static InaRect image_dest_rect(InaRect frame, InaSize image_size, long mode) {
    double iw = image_size.width, ih = image_size.height;
    double fw = frame.size.width, fh = frame.size.height;
    if (iw <= 0 || ih <= 0) return frame;
    double w = iw, h = ih;
    switch (mode) {
    case INA_CONTENT_SCALE_ASPECT_FIT: {
        double s = fw / iw < fh / ih ? fw / iw : fh / ih;
        w = iw * s; h = ih * s;
        break;
    }
    case INA_CONTENT_SCALE_ASPECT_FILL: {
        double s = fw / iw > fh / ih ? fw / iw : fh / ih;
        w = iw * s; h = ih * s;
        break;
    }
    case INA_CONTENT_CENTER: case INA_CONTENT_TOP:
    case INA_CONTENT_BOTTOM: case INA_CONTENT_LEFT:
    case INA_CONTENT_RIGHT: case INA_CONTENT_TOP_LEFT:
    case INA_CONTENT_TOP_RIGHT: case INA_CONTENT_BOTTOM_LEFT:
    case INA_CONTENT_BOTTOM_RIGHT:
        break; /* natural size, positioned below */
    default: /* scaleToFill / redraw */
        return frame;
    }
    double x = frame.origin.x + (fw - w) / 2;
    double y = frame.origin.y + (fh - h) / 2;
    if (mode == INA_CONTENT_LEFT || mode == INA_CONTENT_TOP_LEFT ||
        mode == INA_CONTENT_BOTTOM_LEFT)
        x = frame.origin.x;
    if (mode == INA_CONTENT_RIGHT || mode == INA_CONTENT_TOP_RIGHT ||
        mode == INA_CONTENT_BOTTOM_RIGHT)
        x = frame.origin.x + fw - w;
    if (mode == INA_CONTENT_TOP || mode == INA_CONTENT_TOP_LEFT ||
        mode == INA_CONTENT_TOP_RIGHT)
        y = frame.origin.y;
    if (mode == INA_CONTENT_BOTTOM || mode == INA_CONTENT_BOTTOM_LEFT ||
        mode == INA_CONTENT_BOTTOM_RIGHT)
        y = frame.origin.y + fh - h;
    return (InaRect){{x, y}, {w, h}};
}
static void render_view(InaCGContext *ctx, void *view, InaRect clip) {
    InaUIView *v = view;
    if (!v || v->hidden || v->alpha < 0.01) return;
    InaRect abs = ina_view_absolute_frame(view);
    InaRect visible = rect_intersect(abs, clip);
    double radius = v->layer ? ((InaCALayer *)v->layer)->corner_radius : 0;
    if (!rect_is_empty(visible) && !v->background_color &&
        ina_is_kind_of(view, &ina_def_UIButton.cls)) {
        ina_fb_fill_rounded(ctx, visible, radius > 0 ? radius : 10,
                            (InaRGBA){0.0, 0.48, 1.0, v->alpha});
    }
    if (!rect_is_empty(visible) && v->background_color) {
        InaRGBA c = color_to_rgba(v->background_color, (InaRGBA){0, 0, 0, 0});
        c.a *= v->alpha;
        /* pressed (highlighted) controls render darker, as in UIKit */
        if (ina_is_kind_of(view, &ina_def_UIControl.cls) &&
            control_highlighted(view, NULL)) {
            c.r *= 0.7; c.g *= 0.7; c.b *= 0.7;
        }
        if (c.a > 0) ina_fb_fill_rounded(ctx, visible, radius, c);
    }
    if (ina_is_kind_of(view, &ina_def_UIImageView.cls)) {
        InaUIImageView *image_view = view;
        void *image = image_view->image;
        if (image && ina_is_kind_of(image, &ina_def_UIImage.cls)) {
            InaCGImage *cg = ((InaUIImage *)image)->cg_image;
            long mode = view_has_layout_fields(view) ? v->content_mode
                                                     : INA_CONTENT_SCALE_TO_FILL;
            InaRect dest = image_dest_rect(abs, image_size(image, NULL), mode);
            /* aspectFill/natural-size overflow is bounded by the
               inherited clip, and by the image view's own frame when
               clipsToBounds is set, as in UIKit */
            InaRect image_clip = v->clips_to_bounds
                ? rect_intersect(clip, abs) : clip;
            draw_cgimage(ctx, cg, dest, image_clip, v->alpha);
        }
    }
    if (!rect_is_empty(visible) &&
        ina_is_kind_of(view, &ina_def_UILabel.cls)) {
        InaUILabel *l = view;
        const char *text = ina_nsstring_utf8(l->text);
        double size = l->font ? ((InaUIFont *)l->font)->size : 17;
        int bold = l->font ? ((InaUIFont *)l->font)->bold : 0;
        double tw = ina_text_width(text, size);
        double x = abs.origin.x + 4;
        if (l->alignment == 1) x = abs.origin.x + (abs.size.width - tw) / 2;
        else if (l->alignment == 2) x = abs.origin.x + abs.size.width - tw - 4;
        double y = abs.origin.y + (abs.size.height - size) / 2;
        InaRGBA c = color_to_rgba(l->text_color, (InaRGBA){0, 0, 0, 1});
        ina_fb_draw_text(ctx, text, x, y, size, c, bold);
    }
    if (!rect_is_empty(visible) &&
        ina_is_kind_of(view, &ina_def_UIButton.cls)) {
        InaUIButton *b = view;
        const char *text = ina_nsstring_utf8(b->title);
        double size = b->title_font ? ((InaUIFont *)b->title_font)->size : 17;
        double tw = ina_text_width(text, size);
        double x = abs.origin.x + (abs.size.width - tw) / 2;
        double y = abs.origin.y + (abs.size.height - size) / 2;
        InaRGBA c = color_to_rgba(b->title_color, (InaRGBA){1, 1, 1, 1});
        ina_fb_draw_text(ctx, text, x, y, size, c, 0);
    }
    /* clipsToBounds (default on UIScrollView) bounds the subtree;
       otherwise children may draw outside this view, as in UIKit */
    InaRect child_clip = v->clips_to_bounds ? rect_intersect(clip, abs)
                                            : clip;
    if (!rect_is_empty(child_clip))
        for (long i = 0; i < v->sub_count; i++)
            render_view(ctx, v->subviews[i], child_clip);
}
void ina_render_window(void *window, const char *png_path) {
    InaUIView *w = window;
    if (window) ina_layout_if_needed(window); /* solve before drawing */
    int width = w && w->frame.size.width > 0 ? (int)w->frame.size.width : 440;
    int height = w && w->frame.size.height > 0 ? (int)w->frame.size.height : 956;
    InaCGContext *ctx = ina_fb_create(width, height);
    ina_fb_fill_rect(ctx, (InaRect){{0, 0}, {(double)width, (double)height}},
                     (InaRGBA){1, 1, 1, 1});
    render_view(ctx, window,
                (InaRect){{0, 0}, {(double)width, (double)height}});
    if (png_path && ina_fb_write_png(ctx, png_path))
        fprintf(stderr, "[ina-ui] frame rendered %dx%d -> %s\n", width, height, png_path);
    ina_fb_free(ctx);
}
/* ---------- touch dispatch ----------
   One window's worth of active pointers (the runtime has a single key
   window). The hit view captured at BEGAN keeps the whole gesture.
   UIControl targets get control events + pressed state; other views
   get touchesBegan/Moved/Ended/Cancelled with a real UITouch/UIEvent,
   forwarded up the superview chain (then the root view controller)
   when the hit view does not override the method. */
static InaTouchState touch_state;
static void *touch_window; /* window the active tracks belong to */
static struct {
    void *target;
    double time;
    InaPoint point;
    long tap_count;
} last_tap;

static double touch_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}
static int point_inside_view(void *view, InaPoint window_point) {
    return ina_rect_contains_point(ina_view_absolute_frame(view),
                                   window_point);
}
static const char *touch_selector(int phase) {
    switch (phase) {
    case INA_TOUCH_PHASE_BEGAN: return "touchesBegan:withEvent:";
    case INA_TOUCH_PHASE_MOVED:
    case INA_TOUCH_PHASE_STATIONARY: return "touchesMoved:withEvent:";
    case INA_TOUCH_PHASE_ENDED: return "touchesEnded:withEvent:";
    default: return "touchesCancelled:withEvent:";
    }
}
/* Deliver to the first responder in the chain that actually overrides
   the selector (the UIResponder base implementation is a noop, which
   is how an override is recognised). Returns 1 if delivered. */
static int deliver_touches(void *hit, void *window, int phase, void *event) {
    const char *sel = touch_selector(phase);
    void *touches = ina_msg0(event, "allTouches");
    for (void *view = hit; view; view = ((InaUIView *)view)->superview) {
        InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)view, sel);
        if (imp && (void *)imp != (void *)responder_noop) {
            ((void (*)(void *, void *, void *, void *))imp)(
                view, (void *)sel, touches, event);
            return 1;
        }
        if (view == window) break;
    }
    /* then the root view controller, if the hit is inside its view */
    if (window && ina_is_kind_of(window, &ina_def_UIWindow.cls)) {
        void *vc = ((InaUIWindow *)window)->root_vc;
        if (vc) {
            InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)vc, sel);
            if (imp && (void *)imp != (void *)responder_noop) {
                ((void (*)(void *, void *, void *, void *))imp)(
                    vc, (void *)sel, touches, event);
                return 1;
            }
        }
    }
    return 0;
}
/* Recompute a control's pressed appearance from all live tracks:
   highlighted while any tracked finger is inside it. */
static void control_refresh_pressed(void *control) {
    InaControlState *st = control_state(control, 1);
    int tracking = 0, inside = 0;
    for (int i = 0; i < INA_TOUCH_MAX_POINTERS; i++) {
        InaTouchTrack *t = &touch_state.tracks[i];
        if (t->active && t->target == control) {
            tracking = 1;
            if (t->inside) inside = 1;
        }
    }
    st->tracking = tracking;
    st->touch_inside = inside;
    st->highlighted = (tracking && inside && st->enabled) ? 1 : 0;
}

int ina_dispatch_touch(void *window, const InaTouchEvent *event_in) {
    if (!window || !event_in) return 0;
    if (!isfinite(event_in->x) || !isfinite(event_in->y)) return 0;
    InaTouchEvent event = *event_in;
    if (event.timestamp == 0) event.timestamp = touch_now();
    InaPoint point = {event.x, event.y};

    if (event.phase == INA_TOUCH_PHASE_BEGAN) {
        if (touch_window && touch_window != window &&
            ina_touch_state_active_count(&touch_state) > 0)
            ina_dispatch_touch_cancel_all(touch_window);
        touch_window = window;
        ina_layout_if_needed(window); /* hit test laid-out frames */
        void *hit = view_hit_test(window, NULL, point, NULL);
        fprintf(stderr, "[ina-ui] touch down %.0f,%.0f hit %s\n", point.x,
                point.y, hit ? ina_class_name(*(InaClass **)hit) : "nil");
        if (!hit) return 0;
        long tap_count = 1;
        if (last_tap.target == hit &&
            event.timestamp - last_tap.time < 0.35 &&
            fabs(point.x - last_tap.point.x) < 44 &&
            fabs(point.y - last_tap.point.y) < 44)
            tap_count = last_tap.tap_count + 1;
        InaTouchTrack snap;
        if (ina_touch_state_begin(&touch_state, &event, hit, 1, tap_count,
                                  &snap) != INA_TOUCH_BEGAN)
            return 0; /* duplicate pointer id / table full */
        retain_obj(hit);
        void *touch = ina_touch_object_new(event.phase, point, point, hit,
                                           window, event.timestamp,
                                           tap_count, event.pressure,
                                           (long)event.pointer_id);
        void *uievent = ina_event_object_new(touch);
        if (ina_is_kind_of(hit, &ina_def_UIControl.cls) &&
            control_is_enabled(hit)) {
            control_refresh_pressed(hit);
            control_send_actions_event(hit, INA_CONTROL_EVENT_TOUCH_DOWN,
                                       uievent);
        }
        deliver_touches(hit, window, event.phase, uievent);
        return 1;
    }

    if (event.phase != INA_TOUCH_PHASE_MOVED &&
        event.phase != INA_TOUCH_PHASE_STATIONARY &&
        event.phase != INA_TOUCH_PHASE_ENDED &&
        event.phase != INA_TOUCH_PHASE_CANCELLED)
        return 0;
    InaTouchTrack *live =
        ina_touch_state_find(&touch_state, event.pointer_id);
    if (!live || touch_window != window) return 0;
    void *hit = live->target;
    int was_inside = live->inside;
    long tap_count = live->tap_count;
    int inside = point_inside_view(hit, point);
    InaTouchTrack snap;
    int outcome = ina_touch_state_update(&touch_state, &event, inside, &snap);
    if (outcome == INA_TOUCH_IGNORED) return 0;
    void *touch = ina_touch_object_new(event.phase, point, snap.previous,
                                       hit, window, event.timestamp,
                                       tap_count, event.pressure,
                                       (long)event.pointer_id);
    void *uievent = ina_event_object_new(touch);
    int is_control = ina_is_kind_of(hit, &ina_def_UIControl.cls) &&
                     control_is_enabled(hit);
    if (is_control) {
        if (outcome == INA_TOUCH_MOVED) {
            control_refresh_pressed(hit);
            unsigned long mask = inside
                ? INA_CONTROL_EVENT_TOUCH_DRAG_INSIDE
                : INA_CONTROL_EVENT_TOUCH_DRAG_OUTSIDE;
            if (inside && !was_inside)
                mask |= INA_CONTROL_EVENT_TOUCH_DRAG_ENTER;
            if (!inside && was_inside)
                mask |= INA_CONTROL_EVENT_TOUCH_DRAG_EXIT;
            control_send_actions_event(hit, mask, uievent);
        } else {
            /* clear pressed before the action runs, so a handler
               reading isHighlighted/state sees the released state */
            control_refresh_pressed(hit);
            if (outcome == INA_TOUCH_ENDED_INSIDE)
                control_send_actions_event(
                    hit,
                    INA_CONTROL_EVENT_TOUCH_UP_INSIDE |
                        INA_CONTROL_EVENT_PRIMARY_ACTION,
                    uievent);
            else if (outcome == INA_TOUCH_ENDED_OUTSIDE)
                control_send_actions_event(
                    hit, INA_CONTROL_EVENT_TOUCH_UP_OUTSIDE, uievent);
            else
                control_send_actions_event(
                    hit, INA_CONTROL_EVENT_TOUCH_CANCEL, uievent);
        }
    }
    deliver_touches(hit, window, event.phase, uievent);
    if (outcome == INA_TOUCH_ENDED_INSIDE ||
        outcome == INA_TOUCH_ENDED_OUTSIDE) {
        last_tap.target = hit;
        last_tap.time = event.timestamp;
        last_tap.point = point;
        last_tap.tap_count = tap_count;
    }
    if (ina_touch_state_active_count(&touch_state) == 0) touch_window = NULL;
    return 1;
}

static InaSize window_size_pt(void *window) {
    InaUIView *w = window;
    if (w && w->frame.size.width > 0 && w->frame.size.height > 0)
        return w->frame.size;
    return (InaSize){440, 956};
}
int ina_dispatch_touch_normalized(void *window, int phase, int64_t pointer_id,
                                  double nx, double ny, double timestamp) {
    InaSize size = window_size_pt(window);
    InaTouchEvent event;
    if (!ina_touch_event_from_normalized(&event, phase, pointer_id, nx, ny,
                                         size.width, size.height, timestamp))
        return 0;
    return ina_dispatch_touch(window, &event);
}
int ina_dispatch_touch_pixels(void *window, int phase, int64_t pointer_id,
                              double px, double py, double surface_w_px,
                              double surface_h_px, double timestamp) {
    InaSize size = window_size_pt(window);
    InaTouchEvent event;
    if (!ina_touch_event_from_pixels(&event, phase, pointer_id, px, py,
                                     surface_w_px, surface_h_px, size.width,
                                     size.height, timestamp))
        return 0;
    return ina_dispatch_touch(window, &event);
}
int ina_dispatch_touch_cancel_all(void *window) {
    int cancelled = 0;
    for (int i = 0; i < INA_TOUCH_MAX_POINTERS; i++) {
        InaTouchTrack *t = &touch_state.tracks[i];
        if (!t->active) continue;
        InaTouchEvent event = {t->pointer_id, INA_TOUCH_PHASE_CANCELLED,
                               t->current.x, t->current.y, touch_now(), 0};
        cancelled += ina_dispatch_touch(window, &event);
    }
    return cancelled;
}
int ina_simulate_tap(void *window, double x, double y) {
    InaTouchEvent down = {0, INA_TOUCH_PHASE_BEGAN, x, y, 0, 0};
    InaTouchEvent up = {0, INA_TOUCH_PHASE_ENDED, x, y, 0, 0};
    if (!ina_dispatch_touch(window, &down)) return 0;
    return ina_dispatch_touch(window, &up);
}
/* INA_TOUCH_SCRIPT="down:220,268;move:220,900;up:220,900" in window
   points, or with a trailing n for normalized coordinates:
   "down:0.5,0.28n;up:0.5,0.28n". Optional pointer id: "down@2:..".
   Runs instead of the automatic first-button tap. Returns events run. */
static int run_touch_script(void *window, const char *script) {
    int ran = 0;
    const char *p = script;
    while (*p) {
        while (*p == ';' || *p == ' ') p++;
        if (!*p) break;
        int phase;
        if (!strncmp(p, "down", 4)) { phase = INA_TOUCH_PHASE_BEGAN; p += 4; }
        else if (!strncmp(p, "move", 4)) { phase = INA_TOUCH_PHASE_MOVED; p += 4; }
        else if (!strncmp(p, "up", 2)) { phase = INA_TOUCH_PHASE_ENDED; p += 2; }
        else if (!strncmp(p, "cancel", 6)) { phase = INA_TOUCH_PHASE_CANCELLED; p += 6; }
        else break;
        long pointer_id = 0;
        if (*p == '@') pointer_id = strtol(p + 1, (char **)&p, 10);
        if (*p != ':') break;
        p++;
        char *end;
        double x = strtod(p, &end);
        if (end == p || *end != ',') break;
        p = end + 1;
        double y = strtod(p, &end);
        if (end == p) break;
        p = end;
        if (*p == 'n') {
            p++;
            ran += ina_dispatch_touch_normalized(window, phase, pointer_id,
                                                 x, y, 0);
        } else {
            InaTouchEvent event = {pointer_id, phase, x, y, 0, 0};
            ran += ina_dispatch_touch(window, &event);
        }
        ina_dispatch_drain_main();
    }
    fprintf(stderr, "[ina-ui] touch script ran %d events\n", ran);
    return ran;
}
static void *find_first_button(void *view) {
    InaUIView *v = view;
    if (!v) return NULL;
    if (ina_is_kind_of(view, &ina_def_UIButton.cls)) return view;
    for (long i = 0; i < v->sub_count; i++) {
        void *found = find_first_button(v->subviews[i]);
        if (found) return found;
    }
    return NULL;
}

/* ---------- UIApplicationMain + class name helpers ---------- */
static void *ina_ns_class_from_string(void *name) {
    return ina_class_named(ina_nsstring_utf8(name));
}
static void *ina_ns_string_from_class(InaClass *cls) {
    return ina_nsstring_new(ina_class_name(cls), -1);
}

static int ina_ui_application_main(int argc, char **argv,
                                   void *principal_class_name,
                                   void *delegate_class_name) {
    (void)argc; (void)argv; (void)principal_class_name;
    ina_runtime_init();
    void *app = app_shared(&ina_def_UIApplication.cls, NULL);
    InaClass *delegate_cls = delegate_class_name
        ? ina_class_named(ina_nsstring_utf8(delegate_class_name)) : NULL;
    void *delegate = NULL;
    if (delegate_cls) {
        delegate = ina_alloc_object(delegate_cls);
        if (ina_responds(delegate, "init")) ina_msg0(delegate, "init");
        ((InaUIApplication *)app)->delegate = delegate;
    }
    if (delegate && ina_responds(delegate, "application:didFinishLaunchingWithOptions:")) {
        InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)delegate,
                                            "application:didFinishLaunchingWithOptions:");
        ((void *(*)(void *, void *, void *, void *))imp)(
            delegate, (void *)"application:didFinishLaunchingWithOptions:", app, NULL);
    }
    ina_dispatch_drain_main();
    void *window = ((InaUIApplication *)app)->key_window;
    if (!window && delegate && ina_responds(delegate, "window"))
        window = ina_msg0(delegate, "window");
    const char *frame_path = getenv("INA_FRAME_PNG");
    if (!frame_path) frame_path = "frame.png";
    const char *after_path = getenv("INA_FRAME_AFTER_PNG");
    if (!after_path) after_path = "frame-after.png";
    if (window) {
        ina_render_window(window, frame_path);
        double tap_x = -1, tap_y = -1;
        const char *env_x = getenv("INA_TAP_X"), *env_y = getenv("INA_TAP_Y");
        if (env_x && env_y) {
            tap_x = atof(env_x);
            tap_y = atof(env_y);
        } else {
            void *button = find_first_button(window);
            if (button) {
                InaRect abs = ina_view_absolute_frame(button);
                tap_x = abs.origin.x + abs.size.width / 2;
                tap_y = abs.origin.y + abs.size.height / 2;
            }
        }
        const char *script = getenv("INA_TOUCH_SCRIPT");
        if (script && *script)
            run_touch_script(window, script);
        else if (tap_x >= 0)
            ina_simulate_tap(window, tap_x, tap_y);
        ina_dispatch_drain_main();
        ina_render_window(window, after_path);
    } else {
        fprintf(stderr, "[ina-ui] no key window after launch\n");
    }
    return 0;
}

struct InaSym { const char *name; void *addr; };
#define CLS_SYM(n) {"_OBJC_CLASS_$_" #n, &ina_def_##n.cls}, \
                   {"_OBJC_METACLASS_$_" #n, &ina_def_##n.meta}
const struct InaSym ina_uikit_symbols[] = {
    CLS_SYM(UIResponder), CLS_SYM(UIView), CLS_SYM(UILabel),
    CLS_SYM(UIControl), CLS_SYM(UIButton), CLS_SYM(UIViewController),
    CLS_SYM(UIWindow), CLS_SYM(UIApplication), CLS_SYM(UIColor),
    CLS_SYM(UIFont), CLS_SYM(UIScreen), CLS_SYM(UIScrollView),
    CLS_SYM(UIImage), CLS_SYM(UIImageView),
    CLS_SYM(UINavigationController), CLS_SYM(NSLayoutConstraint),
    CLS_SYM(NSLayoutAnchor), CLS_SYM(NSLayoutXAxisAnchor),
    CLS_SYM(NSLayoutYAxisAnchor), CLS_SYM(NSLayoutDimension),
    CLS_SYM(UITouch), CLS_SYM(UIEvent),
    CLS_SYM(UIAlertController),
    CLS_SYM(UIBarButtonItem),
    CLS_SYM(UIBarButtonItemAppearance),
    CLS_SYM(UIBezierPath),
    CLS_SYM(UIBlurEffect),
    CLS_SYM(UICollectionReusableView),
    CLS_SYM(UICollectionView),
    CLS_SYM(UICollectionViewCell),
    CLS_SYM(UICollectionViewCompositionalLayout),
    CLS_SYM(UICollectionViewCompositionalLayoutConfiguration),
    CLS_SYM(UICollectionViewController),
    CLS_SYM(UICollectionViewDropProposal),
    CLS_SYM(UICollectionViewFlowLayout),
    CLS_SYM(UICollectionViewLayoutInvalidationContext),
    CLS_SYM(UICollectionViewListCell),
    CLS_SYM(UIContextualAction),
    CLS_SYM(UIDeferredMenuElement),
    CLS_SYM(UIDragItem),
    CLS_SYM(UIPreviewParameters),
    CLS_SYM(UIDragPreviewParameters),
    CLS_SYM(UIFontDescriptor),
    CLS_SYM(UIImagePickerController),
    CLS_SYM(UIImageSymbolConfiguration),
    CLS_SYM(UIMotionEffect),
    CLS_SYM(UIInterpolatingMotionEffect),
    CLS_SYM(UIKeyCommand),
    CLS_SYM(UIMotionEffectGroup),
    CLS_SYM(UINavigationBar),
    CLS_SYM(UINavigationBarAppearance),
    CLS_SYM(UINib),
    CLS_SYM(UIOpenURLContext),
    CLS_SYM(UIPanGestureRecognizer),
    CLS_SYM(UIProgressView),
    CLS_SYM(UIRefreshControl),
    CLS_SYM(UIScene),
    CLS_SYM(UISceneConfiguration),
    CLS_SYM(UISceneSession),
    CLS_SYM(UISearchController),
    CLS_SYM(UISheetPresentationControllerDetent),
    CLS_SYM(UISpringTimingParameters),
    CLS_SYM(UIStackView),
    CLS_SYM(UIStoryboard),
    CLS_SYM(UIStoryboardSegue),
    CLS_SYM(UISwipeActionsConfiguration),
    CLS_SYM(UISwipeGestureRecognizer),
    CLS_SYM(UITab),
    CLS_SYM(UITabBarController),
    CLS_SYM(UITableViewCell),
    CLS_SYM(UITableViewController),
    CLS_SYM(UITableViewHeaderFooterView),
    CLS_SYM(UITapGestureRecognizer),
    CLS_SYM(UITargetedPreview),
    CLS_SYM(UITextField),
    CLS_SYM(UITextView),
    CLS_SYM(UIVibrancyEffect),
    CLS_SYM(UIViewPropertyAnimator),
    CLS_SYM(UIVisualEffectView),
    CLS_SYM(UIWindowScene),
    {"_ina_dispatch_touch", (void *)ina_dispatch_touch},
    {"_ina_dispatch_touch_normalized",
     (void *)ina_dispatch_touch_normalized},
    {"_ina_dispatch_touch_pixels", (void *)ina_dispatch_touch_pixels},
    {"_ina_dispatch_touch_cancel_all",
     (void *)ina_dispatch_touch_cancel_all},
    {"_UIApplicationMain", (void *)ina_ui_application_main},
    {"_NSClassFromString", (void *)ina_ns_class_from_string},
    {"_NSStringFromClass", (void *)ina_ns_string_from_class},
    {NULL, NULL},
};
const int ina_uikit_symbol_count =
    (int)(sizeof(ina_uikit_symbols) / sizeof(ina_uikit_symbols[0])) - 1;
