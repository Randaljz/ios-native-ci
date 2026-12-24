/* Clean-room QuartzCore/CoreAnimation layer basics: CALayer tree,
   CATransaction. Animation timing/interpolation is later work.
   No Apple code. */
#include "ina_ui.h"
#include <stdlib.h>
#include <string.h>

extern InaHostClassDef ina_def_CALayer;

static void *layer_layer(InaClass *cls, void *sel) {
    (void)sel;
    void *obj = ina_alloc_object(cls);
    InaCALayer *l = obj;
    l->opacity = 1;
    return obj;
}
static void *layer_init(void *self, void *sel) {
    (void)sel;
    ((InaCALayer *)self)->opacity = 1;
    return self;
}
static InaRect layer_frame(void *self, void *sel) { (void)sel; return ((InaCALayer *)self)->frame; }
static void layer_set_frame(void *self, void *sel, InaRect f) {
    (void)sel;
    InaCALayer *l = self;
    l->frame = f;
    l->bounds = (InaRect){{0, 0}, f.size};
    l->position = (InaPoint){f.origin.x + f.size.width / 2,
                             f.origin.y + f.size.height / 2};
}
static InaRect layer_bounds(void *self, void *sel) { (void)sel; return ((InaCALayer *)self)->bounds; }
static void layer_set_bounds(void *self, void *sel, InaRect b) {
    (void)sel; ((InaCALayer *)self)->bounds = b;
}
static InaPoint layer_position(void *self, void *sel) { (void)sel; return ((InaCALayer *)self)->position; }
static void layer_set_position(void *self, void *sel, InaPoint p) {
    (void)sel;
    InaCALayer *l = self;
    l->position = p;
    l->frame.origin.x = p.x - l->frame.size.width / 2;
    l->frame.origin.y = p.y - l->frame.size.height / 2;
}
static void *layer_bg(void *self, void *sel) { (void)sel; return ((InaCALayer *)self)->background_color; }
static void layer_set_bg(void *self, void *sel, void *c) {
    (void)sel; ((InaCALayer *)self)->background_color = c;
}
static double layer_corner(void *self, void *sel) { (void)sel; return ((InaCALayer *)self)->corner_radius; }
static void layer_set_corner(void *self, void *sel, double r) {
    (void)sel; ((InaCALayer *)self)->corner_radius = r;
}
static double layer_opacity(void *self, void *sel) { (void)sel; return ((InaCALayer *)self)->opacity; }
static void layer_set_opacity(void *self, void *sel, double o) {
    (void)sel; ((InaCALayer *)self)->opacity = o;
}
static void layer_add_sublayer(void *self, void *sel, void *sub) {
    (void)sel;
    InaCALayer *l = self;
    if (l->sub_count == l->sub_cap) {
        l->sub_cap = l->sub_cap ? l->sub_cap * 2 : 4;
        l->sublayers = realloc(l->sublayers, sizeof(void *) * (size_t)l->sub_cap);
    }
    l->sublayers[l->sub_count++] = sub;
    ((InaCALayer *)sub)->superlayer = self;
}
static void *layer_sublayers(void *self, void *sel) {
    (void)sel;
    InaCALayer *l = self;
    return ina_nsarray_new(l->sublayers, l->sub_count);
}
static void *layer_superlayer(void *self, void *sel) {
    (void)sel; return ((InaCALayer *)self)->superlayer;
}
static void layer_set_contents(void *self, void *sel, void *c) {
    (void)sel; ((InaCALayer *)self)->contents = c;
}
static void *layer_contents(void *self, void *sel) {
    (void)sel; return ((InaCALayer *)self)->contents;
}
static void layer_noop(void *self, void *sel) { (void)self; (void)sel; }
static void layer_remove_from_super(void *self, void *sel) {
    (void)sel;
    InaCALayer *l = self;
    InaCALayer *parent = l->superlayer;
    if (parent) {
        for (long i = 0; i < parent->sub_count; i++)
            if (parent->sublayers[i] == self) {
                memmove(&parent->sublayers[i], &parent->sublayers[i + 1],
                        sizeof(void *) * (size_t)(parent->sub_count - i - 1));
                parent->sub_count--;
                break;
            }
    }
    l->superlayer = NULL;
}

static const InaHostMethod calayer_methods[] = {
    {"init", "@16@0:8", (void *)layer_init},
    {"frame", "{CGRect={CGPoint=dd}{CGSize=dd}}16@0:8", (void *)layer_frame},
    {"setFrame:", "v48@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16", (void *)layer_set_frame},
    {"bounds", "{CGRect={CGPoint=dd}{CGSize=dd}}16@0:8", (void *)layer_bounds},
    {"setBounds:", "v48@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16", (void *)layer_set_bounds},
    {"position", "{CGPoint=dd}16@0:8", (void *)layer_position},
    {"setPosition:", "v32@0:8{CGPoint=dd}16", (void *)layer_set_position},
    {"backgroundColor", "^{CGColor=}16@0:8", (void *)layer_bg},
    {"setBackgroundColor:", "v24@0:8^{CGColor=}16", (void *)layer_set_bg},
    {"cornerRadius", "d16@0:8", (void *)layer_corner},
    {"setCornerRadius:", "v24@0:8d16", (void *)layer_set_corner},
    {"opacity", "f16@0:8", (void *)layer_opacity},
    {"setOpacity:", "v20@0:8f16", (void *)layer_set_opacity},
    {"addSublayer:", "v24@0:8@16", (void *)layer_add_sublayer},
    {"sublayers", "@16@0:8", (void *)layer_sublayers},
    {"superlayer", "@16@0:8", (void *)layer_superlayer},
    {"contents", "@16@0:8", (void *)layer_contents},
    {"setContents:", "v24@0:8@16", (void *)layer_set_contents},
    {"setNeedsDisplay", "v16@0:8", (void *)layer_noop},
    {"displayIfNeeded", "v16@0:8", (void *)layer_noop},
    {"removeFromSuperlayer", "v16@0:8", (void *)layer_remove_from_super},
};
static const InaHostMethod calayer_class_methods[] = {
    {"layer", "@16@0:8", (void *)layer_layer},
};
InaHostClassDef ina_def_CALayer = {
    .methods = {sizeof(calayer_methods) / sizeof(calayer_methods[0]), calayer_methods},
    .class_methods = {1, calayer_class_methods},
    .name = "CALayer", .super_name = "NSObject", .instance_size = sizeof(InaCALayer),
};

/* CATransaction: begin/commit/flush are no-ops in this subset */
static void catransaction_noop(InaClass *cls, void *sel) { (void)cls; (void)sel; }
static const InaHostMethod catransaction_class_methods[] = {
    {"begin", "v16@0:8", (void *)catransaction_noop},
    {"commit", "v16@0:8", (void *)catransaction_noop},
    {"flush", "v16@0:8", (void *)catransaction_noop},
    {"lock", "v16@0:8", (void *)catransaction_noop},
    {"unlock", "v16@0:8", (void *)catransaction_noop},
};
InaHostClassDef ina_def_CATransaction = {
    .methods = {0, NULL},
    .class_methods = {5, catransaction_class_methods},
    .name = "CATransaction", .super_name = "NSObject", .instance_size = sizeof(void *),
};

__attribute__((constructor)) static void register_quartzcore(void) {
    ina_register_host_class(&ina_def_CALayer);
    ina_register_host_class(&ina_def_CATransaction);
}

struct InaSym { const char *name; void *addr; };
const struct InaSym ina_quartz_symbols[] = {
    {"_OBJC_CLASS_$_CALayer", &ina_def_CALayer.cls},
    {"_OBJC_METACLASS_$_CALayer", &ina_def_CALayer.meta},
    {"_OBJC_CLASS_$_CATransaction", &ina_def_CATransaction.cls},
    {"_OBJC_METACLASS_$_CATransaction", &ina_def_CATransaction.meta},
    {NULL, NULL},
};
const int ina_quartz_symbol_count =
    (int)(sizeof(ina_quartz_symbols) / sizeof(ina_quartz_symbols[0])) - 1;
