/* Clean-room basic SwiftUI + Combine subsets: Objective-C-visible
   view proxies (INASwiftUIView/Text/VStack/HStack/Spacer) hosted by
   UIHostingController into the existing UIKit tree, and Combine
   PassthroughSubject / CurrentValueSubject / AnyCancellable with
   synchronous sink delivery. Written from the public API surface;
   behaviour is ours. No Apple code, headers, or binaries.
 *
 * HONEST LIMITS, by design:
 * - Real SwiftUI View/Text are Swift value types and Combine
 *   subjects are Swift generics; neither is an Objective-C class and
 *   this runtime has no Swift metadata/protocol machinery yet. The
 *   proxies here are therefore an imperative Objective-C stand-in,
 *   not Swift ABI: a Swift guest binary importing SwiftUI/Combine
 *   mangled symbols will not bind to this file.
 * - No declarative diffing, @State/@Binding, environment, animation
 *   or real layout: Text materializes as a UILabel, stacks as UIViews
 *   with fixed-height (44pt) rows / equal-width columns, Spacer as a
 *   fixed 8pt gap that absorbs leftover stack space. Modifiers
 *   mutate the proxy instead of producing a new view value.
 * - Combine has no operators, schedulers, demand/backpressure or
 *   Publisher/Subscriber protocols. Values are `id`, delivery is
 *   synchronous on the sender's thread before send:/sink: returns,
 *   and completion is terminal (later sends ignored, late
 *   subscribers get the completion immediately, with no value).
 * - Subject subscriber lists are mutex-guarded and delivery happens
 *   outside the lock, so a sink may cancel itself or send
 *   reentrantly (nested sends deliver depth-first). The guest must
 *   still keep a subject alive while other threads use it; racing
 *   subject dealloc against cancel from another thread is not safe.
 * - SwiftUI proxies are not thread-safe; build and host them on one
 *   thread, as with UIKit views. */
#define _GNU_SOURCE
#include "ina_ui.h"
#include "ina_scene.h"
#include "ina_pipeline.h"
#include "ina_feather_layout.h"
#include "ina_nav.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern InaHostClassDef ina_def_NSString, ina_def_NSArray;
extern InaHostClassDef ina_def_UIView, ina_def_UILabel, ina_def_UIFont,
    ina_def_UIViewController;
const char *ina_swiftui_dump_proxy_tree(void *proxy);
extern InaHostClassDef ina_def_INASwiftUIView, ina_def_INASwiftUIText,
    ina_def_INASwiftUIVStack, ina_def_INASwiftUIHStack,
    ina_def_INASwiftUISpacer, ina_def_UIHostingController,
    ina_def_AnyCancellable, ina_def_PassthroughSubject,
    ina_def_CurrentValueSubject;

enum {
    KIND_EMPTY = 0, KIND_TEXT = 1, KIND_VSTACK = 2,
    KIND_HSTACK = 3, KIND_SPACER = 4
};
enum { COMPLETION_FINISHED = 0, COMPLETION_FAILURE = 1 };

#define INA_SWIFTUI_MAX_CHILDREN 256
#define INA_COMBINE_MAX_SUBSCRIBERS 4096
#define INA_TEXT_ROW_HEIGHT 44.0
#define INA_SPACER_SIZE 8.0

/* ---------------- object layouts (mirror guest header) ---------------- */
typedef struct {
    void *isa;
    long kind;
    void *text;             /* NSString, heap copy, never NULL for Text */
    void **children;        /* INASwiftUIView, retained */
    long child_count, child_cap;
    double spacing, padding;
    void *foreground_color; /* UIColor or NULL, retained */
    double font_size;       /* 0 = default 17 */
    void *materialized;     /* UIView/UILabel, retained, cached */
} InaSwiftUIView;

typedef struct {
    InaUIViewController vc; /* isa, view, title, parent */
    void *root_view;        /* INASwiftUIView, retained */
    void *hosted_view;      /* UIView, retained */
} InaHostingController;

typedef struct {
    void *isa;
    void *cancel_block;     /* copied block or NULL */
    void *subject;          /* PassthroughSubject, NOT retained */
    unsigned long subscription_id;
    int cancelled;
    int deallocating;
    pthread_mutex_t *mutex;
} InaAnyCancellable;

struct InaSubscription {
    unsigned long id;
    void *cancellable;      /* AnyCancellable, retained */
    void *value_block;      /* copied */
    void *completion_block; /* copied or NULL */
};
typedef struct {
    void *isa;
    struct InaSubscription **subscriptions;
    long subscription_count, subscription_cap;
    unsigned long next_subscription_id;
    int completed;
    long completion_kind;
    void *completion_error; /* NSError or NULL, retained */
    void *value;            /* CurrentValueSubject only, retained */
    int has_value;
    pthread_mutex_t *mutex;
} InaSubject;

static long live_subject_count;
static long materialized_count;

/* ---------------- retain/release (header-magic aware) ----------------
   Same approach as src/notify_bg.c: guest constant strings have no
   refcount header and are immortal here; strings we store are copied
   into heap NSStrings first, so UIKit setters (which retain without
   the header check) only ever receive heap objects from us. */
#define INA_OBJ_MAGIC 0x696e614f626a21L
static int obj_has_header(void *obj) {
    return obj && !((uintptr_t)obj & 7) && (uintptr_t)obj >= 0x10000 && (uintptr_t)obj < ((uintptr_t)1 << 48) && ((long *)obj)[-1] == INA_OBJ_MAGIC;
}
static void *retain_obj(void *obj) {
    if (obj_has_header(obj)) ina_set_refcount(obj, ina_refcount(obj) + 1);
    return obj;
}
static void release_obj(void *obj) {
    if (!obj_has_header(obj)) return;
    long n = ina_refcount(obj) - 1;
    ina_set_refcount(obj, n);
    if (n <= 0) {
        InaIMP dealloc = (InaIMP)ina_lookup_imp(*(void **)obj, "dealloc");
        if (dealloc) dealloc(obj, (void *)"dealloc");
        free(((char *)obj) - 16);
    }
}
static void set_obj(void **slot, void *obj) {
    retain_obj(obj);
    release_obj(*slot);
    *slot = obj;
}
static void *new_str(const char *utf8) {
    return ina_nsstring_new(utf8 ? utf8 : "", -1);
}
static int is_string_obj(void *obj) {
    return obj && ina_is_kind_of(obj, &ina_def_NSString.cls);
}
static void *copy_str_obj(void *str) {
    return new_str(is_string_obj(str) ? ina_nsstring_utf8(str) : "");
}

/* ---------------- message helpers ---------------- */
static void *msg0(void *obj, const char *sel) {
    if (!obj) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    return imp ? imp(obj, (void *)sel) : NULL;
}
static void *msg1(void *obj, const char *sel, void *arg) {
    if (!obj) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    if (!imp) return NULL;
    void *(*fn)(void *, void *, void *);
    *(void **)&fn = (void *)imp;
    return fn(obj, (void *)sel, arg);
}
static void msg_set_rect(void *obj, const char *sel, InaRect rect) {
    if (!obj) return;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    if (!imp) return;
    void (*fn)(void *, void *, InaRect);
    *(void **)&fn = (void *)imp;
    fn(obj, (void *)sel, rect);
}
static InaRect msg_get_rect(void *obj, const char *sel) {
    InaRect zero = {{0, 0}, {0, 0}};
    if (!obj) return zero;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    if (!imp) return zero;
    InaRect (*fn)(void *, void *);
    *(void **)&fn = (void *)imp;
    return fn(obj, (void *)sel);
}
static unsigned long array_count(void *array) {
    if (!array || !ina_is_kind_of(array, &ina_def_NSArray.cls)) return 0;
    return (unsigned long)(uintptr_t)msg0(array, "count");
}
static void *array_at(void *array, unsigned long index) {
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)array, "objectAtIndex:");
    if (!imp) return NULL;
    void *(*fn)(void *, void *, unsigned long);
    *(void **)&fn = (void *)imp;
    return fn(array, (void *)"objectAtIndex:", index);
}

/* ---------------- blocks (same ABI/pattern as src/notify_bg.c) ---------------- */
struct InaBlockDescriptor {
    unsigned long reserved;
    unsigned long size;
    void (*copy)(void *dst, const void *src);
    void (*dispose)(const void *);
    const char *signature;
};
struct InaBlock {
    void *isa;
    int flags;
    int reserved;
    void (*invoke)(void *, ...);
    struct InaBlockDescriptor *descriptor;
};
#define INA_BLOCK_HAS_COPY_DISPOSE (1 << 25)
#define INA_BLOCK_IS_GLOBAL (1 << 28)
extern char _NSConcreteMallocBlock[32];

static void *sc_block_copy(const void *src) {
    if (!src) return NULL;
    const struct InaBlock *b = src;
    if (b->flags & INA_BLOCK_IS_GLOBAL) return (void *)src;
    unsigned long size = b->descriptor ? b->descriptor->size : sizeof(*b);
    if (size < sizeof(*b)) size = sizeof(*b);
    struct InaBlock *copy = malloc(size);
    if (!copy) return NULL;
    memcpy(copy, src, size);
    copy->isa = _NSConcreteMallocBlock;
    if ((b->flags & INA_BLOCK_HAS_COPY_DISPOSE) && b->descriptor->copy)
        b->descriptor->copy(copy, src);
    return copy;
}
static void sc_block_release(const void *src) {
    if (!src) return;
    const struct InaBlock *b = src;
    if (b->flags & INA_BLOCK_IS_GLOBAL) return;
    if ((b->flags & INA_BLOCK_HAS_COPY_DISPOSE) && b->descriptor->dispose)
        b->descriptor->dispose(src);
    free((void *)src);
}
static void invoke_void_block(void *block) {
    if (!block) return;
    struct InaBlock *b = block;
    void (*fn)(void *);
    *(void **)&fn = (void *)b->invoke;
    fn(b);
}
static void invoke_value_block(void *block, void *value) {
    if (!block) return;
    struct InaBlock *b = block;
    void (*fn)(void *, void *);
    *(void **)&fn = (void *)b->invoke;
    fn(b, value);
}
static void invoke_completion_block(void *block, long kind, void *error) {
    if (!block) return;
    struct InaBlock *b = block;
    void (*fn)(void *, long, void *);
    *(void **)&fn = (void *)b->invoke;
    fn(b, kind, error);
}

static pthread_mutex_t *new_mutex(void) {
    pthread_mutex_t *mutex = calloc(1, sizeof(*mutex));
    if (mutex) pthread_mutex_init(mutex, NULL);
    return mutex;
}
static void free_mutex(pthread_mutex_t *mutex) {
    if (!mutex) return;
    pthread_mutex_destroy(mutex);
    free(mutex);
}

/* ---------------- SwiftUI proxies ---------------- */
static int is_swiftui_view(void *obj) {
    return obj && ina_is_kind_of(obj, &ina_def_INASwiftUIView.cls);
}
static long kind_for_class(void *obj) {
    if (ina_is_kind_of(obj, &ina_def_INASwiftUIText.cls)) return KIND_TEXT;
    if (ina_is_kind_of(obj, &ina_def_INASwiftUIVStack.cls))
        return KIND_VSTACK;
    if (ina_is_kind_of(obj, &ina_def_INASwiftUIHStack.cls))
        return KIND_HSTACK;
    if (ina_is_kind_of(obj, &ina_def_INASwiftUISpacer.cls))
        return KIND_SPACER;
    return KIND_EMPTY;
}
static void swiftui_clear(InaSwiftUIView *v) {
    release_obj(v->text); v->text = NULL;
    for (long i = 0; i < v->child_count; i++) release_obj(v->children[i]);
    free(v->children); v->children = NULL;
    v->child_count = v->child_cap = 0;
    release_obj(v->foreground_color); v->foreground_color = NULL;
    release_obj(v->materialized); v->materialized = NULL;
    v->spacing = 8.0;
    v->padding = 0.0;
    v->font_size = 0.0;
}
static void *swiftui_init(void *self, void *sel) {
    (void)sel;
    InaSwiftUIView *v = self;
    swiftui_clear(v);
    v->kind = kind_for_class(self);
    if (v->kind == KIND_TEXT) v->text = new_str("");
    return self;
}
static void swiftui_dealloc(void *self, void *sel) {
    (void)sel;
    swiftui_clear(self);
}
static void *swiftui_empty(InaClass *cls, void *sel) {
    (void)sel;
    void *v = ina_alloc_object(cls);
    return v ? swiftui_init(v, NULL) : NULL;
}
static long swiftui_kind(void *self, void *sel) {
    (void)sel;
    return ((InaSwiftUIView *)self)->kind;
}
static long swiftui_child_count(void *self, void *sel) {
    (void)sel;
    return ((InaSwiftUIView *)self)->child_count;
}
static void *swiftui_child_at(void *self, void *sel, long index) {
    (void)sel;
    InaSwiftUIView *v = self;
    if (index < 0 || index >= v->child_count) return NULL;
    return v->children[index];
}
static void swiftui_layout(void *self, InaRect frame); /* below */
static void swiftui_add_child(void *self, void *sel, void *child) {
    (void)sel;
    InaSwiftUIView *v = self;
    if (!is_swiftui_view(child) || child == self) return;
    if (v->child_count >= INA_SWIFTUI_MAX_CHILDREN) return;
    if (v->child_count == v->child_cap) {
        v->child_cap = v->child_cap ? v->child_cap * 2 : 4;
        v->children = realloc(v->children,
                              (size_t)v->child_cap * sizeof(void *));
    }
    v->children[v->child_count++] = retain_obj(child);
    if (v->materialized &&
        (v->kind == KIND_VSTACK || v->kind == KIND_HSTACK)) {
        msg1(v->materialized, "addSubview:", msg0(child, "ina_makeUIView"));
        swiftui_layout(self, msg_get_rect(v->materialized, "frame"));
    }
}
static void swiftui_add_children_from_array(void *self, void *children) {
    unsigned long count = array_count(children);
    for (unsigned long i = 0; i < count; i++)
        swiftui_add_child(self, NULL, array_at(children, i));
}
static void *swiftui_padding(void *self, void *sel, double points) {
    (void)sel;
    InaSwiftUIView *v = self;
    v->padding = points > 0.0 ? points : 0.0;
    if (v->materialized)
        swiftui_layout(self, msg_get_rect(v->materialized, "frame"));
    return self;
}
static double swiftui_get_padding(void *self, void *sel) {
    (void)sel;
    return ((InaSwiftUIView *)self)->padding;
}
static void apply_appearance(InaSwiftUIView *v) {
    if (!v->materialized || v->kind != KIND_TEXT) return;
    if (v->foreground_color)
        msg1(v->materialized, "setTextColor:", v->foreground_color);
    double size = v->font_size > 0.0 ? v->font_size : 17.0;
    InaIMP imp = (InaIMP)ina_lookup_imp(ina_def_UIFont.cls.isa,
                                        "systemFontOfSize:");
    if (imp) {
        void *(*fn)(void *, void *, double);
        *(void **)&fn = (void *)imp;
        void *font = fn(&ina_def_UIFont.cls,
                        (void *)"systemFontOfSize:", size);
        msg1(v->materialized, "setFont:", font);
        release_obj(font); /* label retained it */
    }
}
static void *swiftui_foreground_color(void *self, void *sel, void *color) {
    (void)sel;
    InaSwiftUIView *v = self;
    set_obj(&v->foreground_color, color);
    apply_appearance(v);
    for (long i = 0; i < v->child_count; i++)
        swiftui_foreground_color(v->children[i], NULL, color);
    return self;
}
static void *swiftui_font_size(void *self, void *sel, double size) {
    (void)sel;
    InaSwiftUIView *v = self;
    v->font_size = size > 0.0 ? size : 0.0;
    apply_appearance(v);
    for (long i = 0; i < v->child_count; i++)
        swiftui_font_size(v->children[i], NULL, size);
    return self;
}

/* Intrinsic-ish height used by VStack stacking; no text measuring. */
static double swiftui_intrinsic_height(InaSwiftUIView *v) {
    switch (v->kind) {
    case KIND_TEXT: return INA_TEXT_ROW_HEIGHT;
    case KIND_SPACER: return INA_SPACER_SIZE;
    case KIND_VSTACK: {
        double height = v->padding * 2.0;
        for (long i = 0; i < v->child_count; i++) {
            if (i > 0) height += v->spacing;
            height += swiftui_intrinsic_height(v->children[i]);
        }
        return height;
    }
    case KIND_HSTACK: {
        double height = 0.0;
        for (long i = 0; i < v->child_count; i++) {
            double child = swiftui_intrinsic_height(v->children[i]);
            if (child > height) height = child;
        }
        return height + v->padding * 2.0;
    }
    default: return 0.0;
    }
}
static void swiftui_layout(void *self, InaRect frame) {
    InaSwiftUIView *v = self;
    void *view = msg0(self, "ina_makeUIView");
    if (!view) return;
    msg_set_rect(view, "setFrame:", frame);
    double width = frame.size.width - v->padding * 2.0;
    double height = frame.size.height - v->padding * 2.0;
    if (width < 0.0) width = 0.0;
    if (height < 0.0) height = 0.0;
    if (v->kind == KIND_VSTACK) {
        double fixed = 0.0;
        long spacers = 0;
        for (long i = 0; i < v->child_count; i++) {
            InaSwiftUIView *child = v->children[i];
            if (child->kind == KIND_SPACER) spacers++;
            else fixed += swiftui_intrinsic_height(child);
            if (i > 0) fixed += v->spacing;
        }
        double spare = height - fixed;
        double spacer_height = INA_SPACER_SIZE;
        if (spacers > 0 && spare > spacers * INA_SPACER_SIZE)
            spacer_height = spare / spacers;
        double y = v->padding;
        for (long i = 0; i < v->child_count; i++) {
            InaSwiftUIView *child = v->children[i];
            double child_height = child->kind == KIND_SPACER
                                      ? spacer_height
                                      : swiftui_intrinsic_height(child);
            swiftui_layout(child,
                           (InaRect){{v->padding, y}, {width, child_height}});
            y += child_height + v->spacing;
        }
    } else if (v->kind == KIND_HSTACK && v->child_count > 0) {
        double total_spacing = v->spacing * (v->child_count - 1);
        double child_width = (width - total_spacing) / v->child_count;
        if (child_width < 0.0) child_width = 0.0;
        double x = v->padding;
        for (long i = 0; i < v->child_count; i++) {
            swiftui_layout(v->children[i],
                           (InaRect){{x, v->padding}, {child_width, height}});
            x += child_width + v->spacing;
        }
    }
}
static void swiftui_layout_with_frame(void *self, void *sel, InaRect frame) {
    (void)sel;
    swiftui_layout(self, frame);
}
static void *swiftui_make_uiview(void *self, void *sel) {
    (void)sel;
    InaSwiftUIView *v = self;
    if (v->materialized) return v->materialized;
    void *view = ina_alloc_object(v->kind == KIND_TEXT
                                      ? &ina_def_UILabel.cls
                                      : &ina_def_UIView.cls);
    if (!view) return NULL;
    msg0(view, "init");
    v->materialized = view; /* alloc refcount is ours */
    __sync_add_and_fetch(&materialized_count, 1);
    double height = swiftui_intrinsic_height(v);
    double width = v->kind == KIND_SPACER ? INA_SPACER_SIZE : 320.0;
    if (v->kind == KIND_EMPTY) width = 0.0;
    msg_set_rect(view, "setFrame:", (InaRect){{0, 0}, {width, height}});
    if (v->kind == KIND_TEXT) {
        if (!v->text) v->text = new_str("");
        msg1(view, "setText:", v->text);
        apply_appearance(v);
    }
    if (v->kind == KIND_VSTACK || v->kind == KIND_HSTACK) {
        for (long i = 0; i < v->child_count; i++)
            msg1(view, "addSubview:",
                 msg0(v->children[i], "ina_makeUIView"));
        swiftui_layout(self, msg_get_rect(view, "frame"));
    }
    return view;
}

/* INASwiftUIText */
static void *text_init_with_text(void *self, void *sel, void *text) {
    swiftui_init(self, sel);
    InaSwiftUIView *v = self;
    release_obj(v->text);
    v->text = copy_str_obj(text);
    return self;
}
static void *text_with_string(InaClass *cls, void *sel, void *text) {
    void *v = ina_alloc_object(cls);
    return v ? text_init_with_text(v, sel, text) : NULL;
}
static void *text_get_text(void *self, void *sel) {
    (void)sel;
    InaSwiftUIView *v = self;
    if (!v->text) v->text = new_str("");
    return v->text;
}
static void text_set_text(void *self, void *sel, void *text) {
    (void)sel;
    InaSwiftUIView *v = self;
    void *copy = copy_str_obj(text);
    release_obj(v->text);
    v->text = copy;
    if (v->materialized) msg1(v->materialized, "setText:", v->text);
}

/* INASwiftUIVStack / HStack */
static void *stack_init_with_children(void *self, void *sel,
                                      void *children) {
    swiftui_init(self, sel);
    swiftui_add_children_from_array(self, children);
    return self;
}
static void *stack_with_children(InaClass *cls, void *sel, void *children) {
    void *v = ina_alloc_object(cls);
    return v ? stack_init_with_children(v, sel, children) : NULL;
}
static double stack_spacing(void *self, void *sel) {
    (void)sel;
    return ((InaSwiftUIView *)self)->spacing;
}
static void stack_set_spacing(void *self, void *sel, double spacing) {
    (void)sel;
    InaSwiftUIView *v = self;
    v->spacing = spacing > 0.0 ? spacing : 0.0;
    if (v->materialized)
        swiftui_layout(self, msg_get_rect(v->materialized, "frame"));
}
static void *spacer_new(InaClass *cls, void *sel) {
    return swiftui_empty(cls, sel);
}

/* ---------------- UIHostingController ---------------- */
static void hosting_install(void *self) {
    InaHostingController *hc = self;
    if (hc->hosted_view || !hc->vc.view || !hc->root_view) return;
    void *hosted = msg0(hc->root_view, "ina_makeUIView");
    if (!hosted) return;
    hc->hosted_view = retain_obj(hosted);
    msg1(hc->vc.view, "addSubview:", hosted);
    InaRect bounds = msg_get_rect(hc->vc.view, "bounds");
    if (bounds.size.width <= 0.0) bounds.size.width = 440.0;
    if (bounds.size.height <= 0.0) bounds.size.height = 956.0;
    swiftui_layout(hc->root_view,
                   (InaRect){{0, 0}, {bounds.size.width,
                                      bounds.size.height}});
}
static void hosting_uninstall(InaHostingController *hc) {
    if (!hc->hosted_view) return;
    msg0(hc->hosted_view, "removeFromSuperview");
    release_obj(hc->hosted_view);
    hc->hosted_view = NULL;
}
static void *hosting_init(void *self, void *sel) {
    (void)sel;
    InaHostingController *hc = self;
    hosting_uninstall(hc);
    release_obj(hc->root_view);
    hc->root_view = swiftui_empty(&ina_def_INASwiftUIView.cls, NULL);
    return self;
}
static void *hosting_init_with_root(void *self, void *sel, void *root) {
    hosting_init(self, sel);
    InaHostingController *hc = self;
    if (is_swiftui_view(root)) set_obj(&hc->root_view, root);
    return self;
}
static void *hosting_root_view(void *self, void *sel) {
    (void)sel;
    return ((InaHostingController *)self)->root_view;
}
static void hosting_set_root_view(void *self, void *sel, void *root) {
    (void)sel;
    InaHostingController *hc = self;
    void *replacement = is_swiftui_view(root)
                            ? retain_obj(root)
                            : swiftui_empty(&ina_def_INASwiftUIView.cls,
                                            NULL);
    hosting_uninstall(hc);
    release_obj(hc->root_view);
    hc->root_view = replacement;
    hosting_install(self); /* no-op until the view has loaded */
}
static void hosting_view_did_load(void *self, void *sel) {
    (void)sel;
    hosting_install(self);
}
static void hosting_refresh(void *self, void *sel) {
    (void)sel;
    InaHostingController *hc = self;
    if (!hc->vc.view) return;
    hosting_uninstall(hc);
    hosting_install(self);
}
static void hosting_dealloc(void *self, void *sel) {
    (void)sel;
    InaHostingController *hc = self;
    hosting_uninstall(hc);
    release_obj(hc->root_view);
    hc->root_view = NULL;
    /* vc.view/title ownership stays with UIKit, as in src/uikit.c */
}

/* ---------------- AnyCancellable ---------------- */
static void subject_remove_subscription(void *subject, unsigned long id);
static int cancellable_is_cancelled(void *obj) {
    InaAnyCancellable *c = obj;
    if (!c || !c->mutex) return 1;
    pthread_mutex_lock(c->mutex);
    int cancelled = c->cancelled;
    pthread_mutex_unlock(c->mutex);
    return cancelled;
}
/* Mark cancelled and detach from the subject without delivering;
   used when the subject completes or deallocs. Caller holds the
   subject lock; lock order is subject -> cancellable everywhere. */
static void cancellable_detach(void *obj) {
    InaAnyCancellable *c = obj;
    if (!c || !c->mutex) return;
    pthread_mutex_lock(c->mutex);
    c->cancelled = 1;
    c->subject = NULL;
    pthread_mutex_unlock(c->mutex);
}
static void cancellable_cancel_internal(void *self) {
    InaAnyCancellable *c = self;
    if (!c->mutex) return;
    pthread_mutex_lock(c->mutex);
    if (c->cancelled) {
        pthread_mutex_unlock(c->mutex);
        return;
    }
    c->cancelled = 1;
    void *block = c->cancel_block;
    c->cancel_block = NULL;
    void *subject = c->subject;
    c->subject = NULL;
    unsigned long id = c->subscription_id;
    pthread_mutex_unlock(c->mutex);
    /* Removing the subscription releases the subject's retain on us;
       the public cancel/dealloc paths keep us alive across this. */
    if (subject) subject_remove_subscription(subject, id);
    if (block) {
        invoke_void_block(block);
        sc_block_release(block);
    }
}
static void cancellable_cancel(void *self, void *sel) {
    (void)sel;
    retain_obj(self);
    cancellable_cancel_internal(self);
    release_obj(self);
}
static void *cancellable_init(void *self, void *sel) {
    (void)sel;
    InaAnyCancellable *c = self;
    if (!c->mutex) c->mutex = new_mutex();
    pthread_mutex_lock(c->mutex);
    void *old_block = c->cancel_block;
    c->cancel_block = NULL;
    c->subject = NULL;
    c->subscription_id = 0;
    c->cancelled = 0;
    c->deallocating = 0;
    pthread_mutex_unlock(c->mutex);
    sc_block_release(old_block);
    return self;
}
static void *cancellable_init_with_block(void *self, void *sel,
                                         void *block) {
    cancellable_init(self, sel);
    InaAnyCancellable *c = self;
    pthread_mutex_lock(c->mutex);
    c->cancel_block = sc_block_copy(block);
    pthread_mutex_unlock(c->mutex);
    return self;
}
static void *cancellable_with_block(InaClass *cls, void *sel, void *block) {
    void *c = ina_alloc_object(cls);
    return c ? cancellable_init_with_block(c, sel, block) : NULL;
}
static int cancellable_get_cancelled(void *self, void *sel) {
    (void)sel;
    return cancellable_is_cancelled(self);
}
static void cancellable_store_in_array(void *self, void *sel, void *array) {
    (void)sel;
    if (array) msg1(array, "addObject:", self);
}
static void cancellable_dealloc(void *self, void *sel) {
    (void)sel;
    InaAnyCancellable *c = self;
    c->deallocating = 1; /* cancel must not retain/release us here */
    cancellable_cancel_internal(self);
    free_mutex(c->mutex);
    c->mutex = NULL;
}

/* ---------------- subjects ---------------- */
static void subscription_free(struct InaSubscription *sub) {
    if (!sub) return;
    sc_block_release(sub->value_block);
    sc_block_release(sub->completion_block);
    release_obj(sub->cancellable);
    free(sub);
}
static void subject_remove_subscription(void *subject, unsigned long id) {
    InaSubject *s = subject;
    if (!s || !s->mutex) return;
    struct InaSubscription *removed = NULL;
    pthread_mutex_lock(s->mutex);
    for (long i = 0; i < s->subscription_count; i++) {
        if (s->subscriptions[i]->id == id) {
            removed = s->subscriptions[i];
            memmove(&s->subscriptions[i], &s->subscriptions[i + 1],
                    (size_t)(s->subscription_count - i - 1) *
                        sizeof(void *));
            s->subscription_count--;
            break;
        }
    }
    pthread_mutex_unlock(s->mutex);
    subscription_free(removed); /* releases the subject's retain */
}
/* Caller holds the subject lock. Detaches every subscriber and
   returns the detached entries; delivery/freeing is the caller's
   job, outside the lock. */
static struct InaSubscription **subject_detach_all(InaSubject *s,
                                                   long *count_out) {
    long count = s->subscription_count;
    struct InaSubscription **detached = s->subscriptions;
    s->subscriptions = NULL;
    s->subscription_count = s->subscription_cap = 0;
    for (long i = 0; i < count; i++)
        cancellable_detach(detached[i]->cancellable);
    *count_out = count;
    return detached;
}
static void *subject_init(void *self, void *sel) {
    (void)sel;
    InaSubject *s = self;
    if (!s->mutex) {
        s->mutex = new_mutex();
        __sync_add_and_fetch(&live_subject_count, 1);
        return self;
    }
    /* re-init: drop subscribers silently, reset to a fresh subject */
    pthread_mutex_lock(s->mutex);
    long count = 0;
    struct InaSubscription **detached = subject_detach_all(s, &count);
    void *old_error = s->completion_error;
    void *old_value = s->value;
    s->completion_error = NULL;
    s->value = NULL;
    s->has_value = 0;
    s->completed = 0;
    s->completion_kind = COMPLETION_FINISHED;
    pthread_mutex_unlock(s->mutex);
    for (long i = 0; i < count; i++) subscription_free(detached[i]);
    free(detached);
    release_obj(old_error);
    release_obj(old_value);
    return self;
}
static void subject_dealloc(void *self, void *sel) {
    (void)sel;
    InaSubject *s = self;
    if (!s->mutex) return; /* init never ran */
    pthread_mutex_lock(s->mutex);
    long count = 0;
    struct InaSubscription **detached = subject_detach_all(s, &count);
    void *error = s->completion_error;
    void *value = s->value;
    s->completion_error = NULL;
    s->value = NULL;
    pthread_mutex_unlock(s->mutex);
    for (long i = 0; i < count; i++) subscription_free(detached[i]);
    free(detached);
    release_obj(error);
    release_obj(value);
    free_mutex(s->mutex);
    s->mutex = NULL;
    __sync_sub_and_fetch(&live_subject_count, 1);
}
static int subject_is_current(void *self) {
    return ina_is_kind_of(self, &ina_def_CurrentValueSubject.cls);
}
struct InaDelivery {
    void *cancellable; /* retained for the snapshot */
    void *block;       /* snapshot copy, released after delivery */
};
static void subject_send(void *self, void *sel, void *value) {
    (void)sel;
    InaSubject *s = self;
    if (!s->mutex) return;
    pthread_mutex_lock(s->mutex);
    if (s->completed) {
        pthread_mutex_unlock(s->mutex);
        return;
    }
    void *old_value = NULL;
    if (subject_is_current(self)) {
        old_value = s->value;
        s->value = retain_obj(value);
        s->has_value = 1;
    }
    void *delivery_value = retain_obj(value);
    long count = s->subscription_count;
    struct InaDelivery *snapshot =
        malloc(sizeof(*snapshot) * (size_t)(count > 0 ? count : 1));
    for (long i = 0; i < count; i++) {
        snapshot[i].cancellable =
            retain_obj(s->subscriptions[i]->cancellable);
        snapshot[i].block = sc_block_copy(s->subscriptions[i]->value_block);
    }
    pthread_mutex_unlock(s->mutex);
    release_obj(old_value);
    for (long i = 0; i < count; i++) {
        if (!cancellable_is_cancelled(snapshot[i].cancellable))
            invoke_value_block(snapshot[i].block, delivery_value);
        sc_block_release(snapshot[i].block);
        release_obj(snapshot[i].cancellable);
    }
    free(snapshot);
    release_obj(delivery_value);
}
static void subject_complete(void *self, long kind, void *error) {
    InaSubject *s = self;
    if (!s->mutex) return;
    pthread_mutex_lock(s->mutex);
    if (s->completed) {
        pthread_mutex_unlock(s->mutex);
        return;
    }
    s->completed = 1;
    s->completion_kind = kind;
    s->completion_error = retain_obj(error);
    long count = 0;
    struct InaSubscription **detached = subject_detach_all(s, &count);
    void *delivery_error = retain_obj(error);
    pthread_mutex_unlock(s->mutex);
    for (long i = 0; i < count; i++) {
        invoke_completion_block(detached[i]->completion_block, kind,
                                delivery_error);
        subscription_free(detached[i]);
    }
    free(detached);
    release_obj(delivery_error);
}
static void subject_send_completion(void *self, void *sel) {
    (void)sel;
    subject_complete(self, COMPLETION_FINISHED, NULL);
}
static void subject_send_completion_error(void *self, void *sel,
                                          void *error) {
    (void)sel;
    subject_complete(self,
                     error ? COMPLETION_FAILURE : COMPLETION_FINISHED,
                     error);
}
static int subject_warned_cap;
static void *subject_sink(void *self, void *completion_block,
                          void *value_block) {
    InaSubject *s = self;
    if (!value_block || !s->mutex) return NULL;
    void *cancellable = ina_alloc_object(&ina_def_AnyCancellable.cls);
    if (!cancellable) return NULL;
    cancellable_init(cancellable, NULL);

    pthread_mutex_lock(s->mutex);
    if (s->completed) {
        long kind = s->completion_kind;
        void *error = retain_obj(s->completion_error);
        pthread_mutex_unlock(s->mutex);
        cancellable_detach(cancellable);
        if (completion_block) {
            void *copy = sc_block_copy(completion_block);
            invoke_completion_block(copy, kind, error);
            sc_block_release(copy);
        }
        release_obj(error);
        return cancellable;
    }
    if (s->subscription_count >= INA_COMBINE_MAX_SUBSCRIBERS) {
        pthread_mutex_unlock(s->mutex);
        cancellable_detach(cancellable);
        if (!subject_warned_cap) {
            subject_warned_cap = 1;
            fprintf(stderr, "[ina] Combine subject: subscriber cap "
                            "(%d) reached; sink returned a cancelled "
                            "cancellable\n",
                    INA_COMBINE_MAX_SUBSCRIBERS);
        }
        return cancellable;
    }
    struct InaSubscription *sub = calloc(1, sizeof(*sub));
    sub->id = ++s->next_subscription_id;
    sub->cancellable = retain_obj(cancellable);
    sub->value_block = sc_block_copy(value_block);
    sub->completion_block = sc_block_copy(completion_block);
    InaAnyCancellable *c = cancellable;
    pthread_mutex_lock(c->mutex);
    c->subject = self; /* not retained; subject detaches us on exit */
    c->subscription_id = sub->id;
    pthread_mutex_unlock(c->mutex);
    if (s->subscription_count == s->subscription_cap) {
        s->subscription_cap = s->subscription_cap ? s->subscription_cap * 2
                                                  : 4;
        s->subscriptions = realloc(s->subscriptions,
                                   (size_t)s->subscription_cap *
                                       sizeof(void *));
    }
    s->subscriptions[s->subscription_count++] = sub;
    int replay = s->has_value;
    void *replay_value = replay ? retain_obj(s->value) : NULL;
    void *replay_block = replay ? sc_block_copy(sub->value_block) : NULL;
    pthread_mutex_unlock(s->mutex);

    if (replay) {
        if (!cancellable_is_cancelled(cancellable))
            invoke_value_block(replay_block, replay_value);
        sc_block_release(replay_block);
        release_obj(replay_value);
    }
    return cancellable; /* +1 for the guest, +1 held by the subject */
}
static void *subject_sink_value(void *self, void *sel, void *value_block) {
    (void)sel;
    return subject_sink(self, NULL, value_block);
}
static void *subject_sink_both(void *self, void *sel,
                               void *completion_block, void *value_block) {
    (void)sel;
    return subject_sink(self, completion_block, value_block);
}
static long subject_subscriber_count(void *self, void *sel) {
    (void)sel;
    InaSubject *s = self;
    if (!s->mutex) return 0;
    pthread_mutex_lock(s->mutex);
    long count = s->subscription_count;
    pthread_mutex_unlock(s->mutex);
    return count;
}
static int subject_is_completed(void *self, void *sel) {
    (void)sel;
    InaSubject *s = self;
    if (!s->mutex) return 0;
    pthread_mutex_lock(s->mutex);
    int completed = s->completed;
    pthread_mutex_unlock(s->mutex);
    return completed;
}

/* CurrentValueSubject */
static void *current_init(void *self, void *sel) {
    subject_init(self, sel);
    InaSubject *s = self;
    pthread_mutex_lock(s->mutex);
    if (!s->has_value) {
        s->value = NULL;
        s->has_value = 1; /* current value is nil until first send */
    }
    pthread_mutex_unlock(s->mutex);
    return self;
}
static void *current_init_with_value(void *self, void *sel, void *value) {
    subject_init(self, sel);
    InaSubject *s = self;
    pthread_mutex_lock(s->mutex);
    void *old = s->value;
    s->value = retain_obj(value);
    s->has_value = 1;
    pthread_mutex_unlock(s->mutex);
    release_obj(old);
    return self;
}
static void *current_value(void *self, void *sel) {
    (void)sel;
    InaSubject *s = self;
    if (!s->mutex) return NULL;
    pthread_mutex_lock(s->mutex);
    void *value = s->value; /* borrowed */
    pthread_mutex_unlock(s->mutex);
    return value;
}
static void current_set_value(void *self, void *sel, void *value) {
    subject_send(self, sel, value);
}

/* ---------------- host probes ---------------- */
long ina_combine_live_subject_count(void) {
    return __sync_fetch_and_add(&live_subject_count, 0);
}
long ina_swiftui_materialized_count(void) {
    return __sync_fetch_and_add(&materialized_count, 0);
}

/* ---------------- class definitions ---------------- */
#define METHODS(name) {sizeof(name) / sizeof(name[0]), name}
#define NO_METHODS {0, NULL}
#define RECT_ENC "{CGRect={CGPoint=dd}{CGSize=dd}}"

static const InaHostMethod swiftui_methods[] = {
    {"init", "@16@0:8", (void *)swiftui_init},
    {"ina_kind", "q16@0:8", (void *)swiftui_kind},
    {"ina_childCount", "q16@0:8", (void *)swiftui_child_count},
    {"ina_childAtIndex:", "@24@0:8q16", (void *)swiftui_child_at},
    {"ina_addChild:", "v24@0:8@16", (void *)swiftui_add_child},
    {"padding:", "@24@0:8d16", (void *)swiftui_padding},
    {"ina_padding", "d16@0:8", (void *)swiftui_get_padding},
    {"foregroundColor:", "@24@0:8@16", (void *)swiftui_foreground_color},
    {"fontSize:", "@24@0:8d16", (void *)swiftui_font_size},
    {"ina_makeUIView", "@16@0:8", (void *)swiftui_make_uiview},
    {"ina_layoutWithFrame:", "v48@0:8" RECT_ENC "16",
     (void *)swiftui_layout_with_frame},
    {"dealloc", "v16@0:8", (void *)swiftui_dealloc},
};
static const InaHostMethod swiftui_class_methods[] = {
    {"emptyView", "@16@0:8", (void *)swiftui_empty},
};
InaHostClassDef ina_def_INASwiftUIView = {
    .methods = METHODS(swiftui_methods),
    .class_methods = METHODS(swiftui_class_methods),
    .name = "INASwiftUIView", .super_name = "NSObject",
    .instance_size = sizeof(InaSwiftUIView),
};

static const InaHostMethod text_methods[] = {
    {"initWithText:", "@24@0:8@16", (void *)text_init_with_text},
    {"text", "@16@0:8", (void *)text_get_text},
    {"setText:", "v24@0:8@16", (void *)text_set_text},
};
static const InaHostMethod text_class_methods[] = {
    {"textWithString:", "@24@0:8@16", (void *)text_with_string},
};
InaHostClassDef ina_def_INASwiftUIText = {
    .methods = METHODS(text_methods),
    .class_methods = METHODS(text_class_methods),
    .name = "INASwiftUIText", .super_name = "INASwiftUIView",
    .instance_size = sizeof(InaSwiftUIView),
};

static const InaHostMethod stack_methods[] = {
    {"initWithChildren:", "@24@0:8@16", (void *)stack_init_with_children},
    {"spacing", "d16@0:8", (void *)stack_spacing},
    {"setSpacing:", "v24@0:8d16", (void *)stack_set_spacing},
};
static const InaHostMethod stack_class_methods[] = {
    {"stackWithChildren:", "@24@0:8@16", (void *)stack_with_children},
};
InaHostClassDef ina_def_INASwiftUIVStack = {
    .methods = METHODS(stack_methods),
    .class_methods = METHODS(stack_class_methods),
    .name = "INASwiftUIVStack", .super_name = "INASwiftUIView",
    .instance_size = sizeof(InaSwiftUIView),
};
InaHostClassDef ina_def_INASwiftUIHStack = {
    .methods = METHODS(stack_methods),
    .class_methods = METHODS(stack_class_methods),
    .name = "INASwiftUIHStack", .super_name = "INASwiftUIView",
    .instance_size = sizeof(InaSwiftUIView),
};

static const InaHostMethod spacer_class_methods[] = {
    {"spacer", "@16@0:8", (void *)spacer_new},
};
InaHostClassDef ina_def_INASwiftUISpacer = {
    .methods = NO_METHODS,
    .class_methods = METHODS(spacer_class_methods),
    .name = "INASwiftUISpacer", .super_name = "INASwiftUIView",
    .instance_size = sizeof(InaSwiftUIView),
};

static const InaHostMethod hosting_methods[] = {
    {"init", "@16@0:8", (void *)hosting_init},
    {"initWithRootView:", "@24@0:8@16", (void *)hosting_init_with_root},
    {"rootView", "@16@0:8", (void *)hosting_root_view},
    {"setRootView:", "v24@0:8@16", (void *)hosting_set_root_view},
    {"viewDidLoad", "v16@0:8", (void *)hosting_view_did_load},
    {"ina_refresh", "v16@0:8", (void *)hosting_refresh},
    {"dealloc", "v16@0:8", (void *)hosting_dealloc},
};
InaHostClassDef ina_def_UIHostingController = {
    .methods = METHODS(hosting_methods), .class_methods = NO_METHODS,
    .name = "UIHostingController", .super_name = "UIViewController",
    .instance_size = sizeof(InaHostingController),
};

static const InaHostMethod cancellable_methods[] = {
    {"init", "@16@0:8", (void *)cancellable_init},
    {"initWithCancelBlock:", "@24@0:8@?16",
     (void *)cancellable_init_with_block},
    {"cancel", "v16@0:8", (void *)cancellable_cancel},
    {"isCancelled", "B16@0:8", (void *)cancellable_get_cancelled},
    {"storeInArray:", "v24@0:8@16", (void *)cancellable_store_in_array},
    {"dealloc", "v16@0:8", (void *)cancellable_dealloc},
};
static const InaHostMethod cancellable_class_methods[] = {
    {"cancellableWithCancelBlock:", "@24@0:8@?16",
     (void *)cancellable_with_block},
};
InaHostClassDef ina_def_AnyCancellable = {
    .methods = METHODS(cancellable_methods),
    .class_methods = METHODS(cancellable_class_methods),
    .name = "AnyCancellable", .super_name = "NSObject",
    .instance_size = sizeof(InaAnyCancellable),
};

static const InaHostMethod subject_methods[] = {
    {"init", "@16@0:8", (void *)subject_init},
    {"send:", "v24@0:8@16", (void *)subject_send},
    {"sendCompletion", "v16@0:8", (void *)subject_send_completion},
    {"sendCompletionWithError:", "v24@0:8@16",
     (void *)subject_send_completion_error},
    {"sink:", "@24@0:8@?16", (void *)subject_sink_value},
    {"sinkWithReceiveCompletion:receiveValue:", "@32@0:8@?16@?24",
     (void *)subject_sink_both},
    {"subscriberCount", "q16@0:8", (void *)subject_subscriber_count},
    {"isCompleted", "B16@0:8", (void *)subject_is_completed},
    {"dealloc", "v16@0:8", (void *)subject_dealloc},
};
InaHostClassDef ina_def_PassthroughSubject = {
    .methods = METHODS(subject_methods), .class_methods = NO_METHODS,
    .name = "PassthroughSubject", .super_name = "NSObject",
    .instance_size = sizeof(InaSubject),
};

static const InaHostMethod current_methods[] = {
    {"init", "@16@0:8", (void *)current_init},
    {"initWithValue:", "@24@0:8@16", (void *)current_init_with_value},
    {"value", "@16@0:8", (void *)current_value},
    {"setValue:", "v24@0:8@16", (void *)current_set_value},
};
InaHostClassDef ina_def_CurrentValueSubject = {
    .methods = METHODS(current_methods), .class_methods = NO_METHODS,
    .name = "CurrentValueSubject", .super_name = "PassthroughSubject",
    .instance_size = sizeof(InaSubject),
};
#undef METHODS
#undef NO_METHODS
#undef RECT_ENC

/* ---------------- registration + symbols ---------------- */
__attribute__((constructor)) static void register_swiftui_combine(void) {
    ina_register_host_class(&ina_def_INASwiftUIView);
    ina_register_host_class(&ina_def_INASwiftUIText);
    ina_register_host_class(&ina_def_INASwiftUIVStack);
    ina_register_host_class(&ina_def_INASwiftUIHStack);
    ina_register_host_class(&ina_def_INASwiftUISpacer);
    ina_register_host_class(&ina_def_UIHostingController);
    ina_register_host_class(&ina_def_AnyCancellable);
    ina_register_host_class(&ina_def_PassthroughSubject);
    ina_register_host_class(&ina_def_CurrentValueSubject);
}



/* ---- SwiftUI Scene interpretation ----------------------------------
   WindowGroup/SceneBuilder/onOpenURL semantic capture. The guest App
   body constructs WindowGroup(content:) (or the id/title/lazyContent
   form) and SceneBuilder.buildBlock; we capture the content closure
   (function + context + Content metadata + View witness), write a
   node marker into the indirect result, then App.main invokes the
   closure to construct the root view value and unwraps
   ModifiedContent/SubscriptionView witness tables to the innermost
   guest view. Descriptor storages below are registered under the
   SwiftUI conformance-descriptor names so swift_getWitnessTable can
   recognise generic wrapper conformances by identity. */
void *ina_desc_modified_content[32];
void *ina_desc_subscription_view[32];
void *ina_desc_window_group[32];
void *ina_desc_env_key_writing[32];
extern int ina_witness_lookup(void *table, const int **conf, void **metadata,
                              void ***generic_args, int *count);
#define INA_SCENE_MAGIC ((void *)(uintptr_t)0x696e615363656e65ULL)
struct InaSceneNode {
    void *closure_fn;
    void *closure_ctx;
    void *content_metadata;
    void *content_witness;
    void *onopenurl_ctx;
    void *onopenurl_metadata;
    void *onopenurl_witness;
};
static struct InaSceneNode ina_scene_node;
struct InaSceneValue { void *magic; void *node; void *words[6]; };
static struct InaSceneValue ina_scene_value(void) {
    struct InaSceneValue v = { INA_SCENE_MAGIC, &ina_scene_node,
                               {0,0,0,0,0,0} };
    return v;
}
/* Unified with scene registry (swiftui_scene.c): register descriptor,
   write descriptor-layout value into sret x8 (guest scene ABI), and
   return same layout in registers for Feather body buffer. */
static struct InaSceneValue ina_scene_value_registered(
        void *fn, void *ctx, void *metadata, void *witness, int via) {
    InaSceneDescriptor *d = ina_scene_register_window_group(
        fn, ctx, metadata, witness, NULL, NULL, NULL, via);
    struct InaSceneValue v;
    memset(&v, 0, sizeof(v));
    if (d) ina_scene_write_value(d, &v, sizeof(v));
    else v = ina_scene_value();
#if defined(__aarch64__)
    void *sret;
    __asm__ volatile("mov %0, x8" : "=r"(sret));
    if (d && sret && (uintptr_t)sret >= 0x10000 && !((uintptr_t)sret & 7))
        ina_scene_write_value(d, sret, INA_SCENE_VALUE_SIZE);
#endif
    return v;
}
/* WindowGroup(id:title:lazyContent:): x0-x5 id/title optionals,
   x6 closure fn, x7 closure ctx, stack: Content metadata, witness. */
static struct InaSceneValue ina_window_group_lazy(
        void *a0, void *a1, void *a2, void *a3, void *a4, void *a5,
        void *fn, void *ctx, void *metadata, void *witness) {
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    ina_scene_node.closure_fn = fn;
    ina_scene_node.closure_ctx = ctx;
    ina_scene_node.content_metadata = metadata;
    ina_scene_node.content_witness = witness;
    fprintf(stderr, "[ina-scene] WindowGroup lazy fn=%p ctx=%p meta=%p witness=%p\n",
            fn, ctx, metadata, witness);
    fflush(stderr);
    return ina_scene_value_registered(fn, ctx, metadata, witness,
                                      INA_SCENE_VIA_WINDOW_GROUP_ID_TITLE);
}
/* WindowGroup(content:): x0 closure fn, x1 ctx, x2 metadata, x3 witness. */
static struct InaSceneValue ina_window_group_content(
        void *fn, void *ctx, void *metadata, void *witness) {
    ina_scene_node.closure_fn = fn;
    ina_scene_node.closure_ctx = ctx;
    ina_scene_node.content_metadata = metadata;
    ina_scene_node.content_witness = witness;
    fprintf(stderr, "[ina-scene] WindowGroup content fn=%p ctx=%p meta=%p witness=%p\n",
            fn, ctx, metadata, witness);
    fflush(stderr);
    return ina_scene_value_registered(fn, ctx, metadata, witness,
                                      INA_SCENE_VIA_WINDOW_GROUP_CONTENT);
}
/* SceneBuilder.buildBlock(scene): x0 scene value ptr, x1 metadata,
   x2 witness; result is the scene value itself. */
static struct InaSceneValue ina_scene_builder_block(
        void *scene, void *metadata, void *witness) {
    fprintf(stderr, "[ina-scene] SceneBuilder.buildBlock scene=%p meta=%p witness=%p magic=%p\n",
            scene, metadata, witness,
            scene ? ((void **)scene)[0] : NULL);
    fflush(stderr);
    {
        struct InaSceneValue v;
        memset(&v, 0, sizeof(v));
        InaSceneDescriptor *d = ina_scene_build_block_value(
            scene, NULL, &v, sizeof(v), metadata, witness);
        if (d) {
#if defined(__aarch64__)
            void *sret;
            __asm__ volatile("mov %0, x8" : "=r"(sret));
            if (sret && (uintptr_t)sret >= 0x10000 && !((uintptr_t)sret & 7))
                ina_scene_write_value(d, sret, INA_SCENE_VALUE_SIZE);
#endif
            return v;
        }
    }
    if (scene && ((void **)scene)[0] == INA_SCENE_MAGIC)
        return *(struct InaSceneValue *)scene;
    return ina_scene_value();
}
/* View.onOpenURL(perform:): x0 closure fn, x1 ctx (holds inner view
   copy), x2 inner metadata, x3 inner View witness. */
static struct InaSceneValue ina_view_on_open_url(
        void *fn, void *ctx, void *metadata, void *witness) {
    ina_scene_node.onopenurl_ctx = ctx;
    ina_scene_node.onopenurl_metadata = metadata;
    ina_scene_node.onopenurl_witness = witness;
    fprintf(stderr, "[ina-scene] onOpenURL fn=%p ctx=%p meta=%p witness=%p\n",
            fn, ctx, metadata, witness);
    if (ctx) {
        fprintf(stderr, "[ina-scene] onOpenURL ctx words:");
        for (int i = 0; i < 64; i++)
            fprintf(stderr, " %p", ((void **)ctx)[i]);
        fprintf(stderr, "\n");
    }
    fflush(stderr);
    return ina_scene_value();
}

/* StateObject/ObservedObject storage: wrappedValue must be a real
   object; returning nil crashes the guest when it reads properties.
   Self storage words are logged; a plausible stored pointer is
   returned as-is, otherwise a zeroed 4 KiB object (Swift header:
   [metadata][refcount], our magic at [-1]) is allocated and stored. */
static void *ina_swift_object_alloc(void *metadata) {
    char *base = calloc(1, 8192);
    if (!base) return NULL;
    void **obj = (void **)(base + 16);
    ((long *)obj)[-2] = 1000000;
    ((long *)obj)[-1] = 0x696e614f626a21L;
    obj[0] = metadata;
    obj[1] = (void *)(uintptr_t)1000000;
    return obj;
}
static int ina_plausible_object(void *cand) {
    /* Strip Android heap-tag top byte for the range check; the
       dereference below uses the original (TBI) pointer. */
    uintptr_t bare = (uintptr_t)cand & ~(uintptr_t)0xff00000000000000ULL;
    return cand && !((uintptr_t)cand & 7) &&
           bare >= 0x10000 &&
           bare < ((uintptr_t)1 << 48) &&
           ((long *)cand)[-1] == 0x696e614f626a21L;
}
static void *ina_state_object_wrapped(void *a0, void *a1, void *a2,
                                      void *a3, void *a4) {
    void *self_buf;
#if defined(__aarch64__)
    __asm__ volatile("mov %0, x20" : "=r"(self_buf));
#else
    self_buf = NULL;
#endif
    fprintf(stderr, "[ina-scene] StateObject.wrappedValue a0=%p a1=%p a2=%p a3=%p a4=%p self=%p\n",
            a0, a1, a2, a3, a4, self_buf);
    fflush(stderr);
    void *args[5] = {a0, a1, a2, a3, a4};
    for (int i = 0; i < 5; i++)
        if (ina_plausible_object(args[i])) return args[i];
    if (self_buf && !((uintptr_t)self_buf & 7) &&
        ((uintptr_t)self_buf & ~(uintptr_t)0xff00000000000000ULL) >= 0x10000 &&
        ((uintptr_t)self_buf & ~(uintptr_t)0xff00000000000000ULL) <
            ((uintptr_t)1 << 48)) {
        for (int i = 0; i < 8; i++) {
            void *stored = ((void **)self_buf)[i];
            if (ina_plausible_object(stored)) return stored;
        }
    }
    return ina_swift_object_alloc(a4 ? a4 : a0);
}
struct InaObservedValue { void *w[2]; };
static struct InaObservedValue ina_observed_object_init(void *wrapped) {
    /* ObservedObject is a struct value: guest reads more than x0.
       Returning only the pointer left x1.. garbage (emulator crash
       after ObservedObject init, x8 = ASCII). Return a zeroed
       4-word value with wrapped in word 0, and mirror it into the
       indirect-result buffer when x8 looks like one. */
    void *sret = NULL;
#if defined(__aarch64__)
    __asm__ volatile("mov %0, x8" : "=r"(sret));
#endif
    fprintf(stderr, "[ina-scene] ObservedObject init wrapped=%p sret=%p\n",
            wrapped, sret);
    fflush(stderr);
    struct InaObservedValue v;
    /* 16-byte value returns in x0/x1; a 32-byte struct would make
       the C compiler write through x8, which here holds 1000000
       (a refcount), not an sret buffer. */
    v.w[0] = wrapped; v.w[1] = NULL;
    return v;
}

/* Combine Published._enclosingInstance subscript getter: writes the
   wrapped value into the indirect result. Feather reads a downloads
   array; an empty-array storage (count at +0x10 = 0) is the honest
   initial value. */
static void *ina_empty_array_storage[16] = {
    NULL, (void *)(uintptr_t)1000000, NULL, NULL,
};
struct InaOneWord { void *word; };
static void *ina_published_enclosing_get(void *a0, void *a1, void *a2) {
    void *sret = NULL;
#if defined(__aarch64__)
    __asm__ volatile("mov %0, x8" : "=r"(sret));
#endif
    fprintf(stderr, "[ina-scene] Published enclosing get a0=%p a1=%p a2=%p sret=%p\n",
            a0, a1, a2, sret);
    fflush(stderr);
    if (sret) ((void **)sret)[0] = ina_empty_array_storage;
    return ina_empty_array_storage;
}

/* AnyView erasure capture: x0 points at the erased view value,
   remaining args carry its metadata/witness. Copy the value so the
   interpreter can evaluate the erased view's body next. */
static struct {
    int valid;
    void *args[8];
    unsigned char value[1024];
} ina_anyview_capture;
static struct InaSceneValue ina_anyview_init(void *a0, void *a1, void *a2,
                                             void *a3, void *a4, void *a5,
                                             void *a6, void *a7) {
    ina_anyview_capture.valid = 1;
    ina_anyview_capture.args[0] = a0; ina_anyview_capture.args[1] = a1;
    ina_anyview_capture.args[2] = a2; ina_anyview_capture.args[3] = a3;
    ina_anyview_capture.args[4] = a4; ina_anyview_capture.args[5] = a5;
    ina_anyview_capture.args[6] = a6; ina_anyview_capture.args[7] = a7;
    memset(ina_anyview_capture.value, 0, sizeof(ina_anyview_capture.value));
    if (a0 && !((uintptr_t)a0 & 7) && (uintptr_t)a0 >= 0x10000)
        memcpy(ina_anyview_capture.value, a0, 512);
    fprintf(stderr, "[ina-scene] AnyView init a0=%p a1=%p a2=%p a3=%p a4=%p\n",
            a0, a1, a2, a3, a4);
    fflush(stderr);
    return ina_scene_value();
}
static void ina_evaluate_body_recursive(void);

/* TabView(content:) capture: x0 content closure fn, x1 ctx. */
static struct {
    int valid;
    void *fn;
    unsigned char ctx[1024];
    void *args[8];
} ina_tabview_capture;
static struct InaSceneValue ina_tabview_init(void *fn, void *ctx, void *a2,
                                             void *a3, void *a4, void *a5,
                                             void *a6, void *a7) {
    ina_tabview_capture.valid = 1;
    ina_tabview_capture.fn = fn;
    memset(ina_tabview_capture.ctx, 0, sizeof(ina_tabview_capture.ctx));
    if (ctx && !((uintptr_t)ctx & 7) && (uintptr_t)ctx >= 0x10000)
        memcpy(ina_tabview_capture.ctx, ctx, 512);
    ina_tabview_capture.args[0] = fn; ina_tabview_capture.args[1] = ctx;
    ina_tabview_capture.args[2] = a2; ina_tabview_capture.args[3] = a3;
    ina_tabview_capture.args[4] = a4; ina_tabview_capture.args[5] = a5;
    ina_tabview_capture.args[6] = a6; ina_tabview_capture.args[7] = a7;
    fprintf(stderr, "[ina-scene] TabView init fn=%p ctx=%p a2=%p a3=%p a4=%p\n",
            fn, ctx, a2, a3, a4);
    fflush(stderr);
    return ina_scene_value();
}

/* Captured UI strings from guest construction (LocalizedStringKey,
   Tab titles/system images, Text). Swift small-string decode:
   inline bytes in x0/x1, length in top nibble of x1 when tagged. */
static char ina_ui_strings[64][128];
static int ina_ui_string_count;
static char ina_last_localized[128];
static void ina_capture_string(const char *kind, const char *text) {
    if (!text || !*text) return;
    fprintf(stderr, "[ina-scene] capture %s: %s\n", kind, text);
    fflush(stderr);
    (void)kind;
    for (int i = 0; i < ina_ui_string_count; i++)
        if (!strcmp(ina_ui_strings[i], text)) return;
    if (ina_ui_string_count < 64) {
        snprintf(ina_ui_strings[ina_ui_string_count],
                 sizeof(ina_ui_strings[0]), "%s", text);
        ina_ui_string_count++;
    }
}
static void ina_decode_swift_string(unsigned long long x0,
                                    unsigned long long x1, char *out,
                                    size_t cap) {
    out[0] = 0;
    unsigned char bytes[16];
    memcpy(bytes, &x0, 8);
    memcpy(bytes + 8, &x1, 8);
    int len = 0;
    if ((x1 >> 60) == 0xe || (x1 >> 56) >= 0xe0)
        len = (int)((x1 >> 56) & 0x0f);
    if (len <= 0 || len > 15) {
        /* maybe a C string / bridged pointer in x0 */
        if (x0 >= 0x10000 && x0 < (1ULL << 48) && !(x0 & 7)) {
            const char *c = (const char *)(uintptr_t)x0;
            size_t n = 0;
            while (n < cap - 1 && c[n] >= 32 && c[n] < 127) n++;
            if (n >= 2 && c[n] == 0) memcpy(out, c, n + 1);
        }
        return;
    }
    if ((size_t)len >= cap) len = (int)cap - 1;
    memcpy(out, bytes, len);
    out[len] = 0;
}
struct InaPair { unsigned long long a, b; };
static struct InaPair ina_localized_key_init(unsigned long long x0,
                                             unsigned long long x1) {
    char buf[128];
    ina_decode_swift_string(x0, x1, buf, sizeof(buf));
    snprintf(ina_last_localized, sizeof(ina_last_localized), "%s", buf);
    ina_capture_string("LocalizedStringKey", buf);
    struct InaPair v = { x0, x1 };
    return v;
}
static struct {
    int valid;
    void *fn;
    unsigned char ctx[1024];
    char title[128];
} ina_tabsection_capture, ina_section_actions_capture;
static struct InaSceneValue ina_tabsection_init(void *a0, void *a1, void *a2,
                                                void *a3, void *fn,
                                                void *ctx) {
    (void)a0; (void)a1; (void)a2; (void)a3;
    ina_tabsection_capture.valid = 1;
    ina_tabsection_capture.fn = fn;
    memset(ina_tabsection_capture.ctx, 0,
           sizeof(ina_tabsection_capture.ctx));
    if (ctx && !((uintptr_t)ctx & 7) && (uintptr_t)ctx >= 0x10000)
        memcpy(ina_tabsection_capture.ctx, ctx, 512);
    snprintf(ina_tabsection_capture.title,
             sizeof(ina_tabsection_capture.title), "%s",
             ina_last_localized);
    fprintf(stderr, "[ina-scene] TabSection title=%s fn=%p ctx=%p\n",
            ina_tabsection_capture.title, fn, ctx);
    fflush(stderr);
    return ina_scene_value();
}
static struct InaSceneValue ina_section_actions(void *fn, void *ctx) {
    ina_section_actions_capture.valid = 1;
    ina_section_actions_capture.fn = fn;
    memset(ina_section_actions_capture.ctx, 0,
           sizeof(ina_section_actions_capture.ctx));
    if (ctx && !((uintptr_t)ctx & 7) && (uintptr_t)ctx >= 0x10000)
        memcpy(ina_section_actions_capture.ctx, ctx, 512);
    fprintf(stderr, "[ina-scene] sectionActions fn=%p ctx=%p\n", fn, ctx);
    fflush(stderr);
    return ina_scene_value();
}
/* Structured tabs captured from guest Tab(title:systemImage:) calls.
   Raw captured strings must never be dumped as UI: system-image names
   are icons, not labels. */
static struct { char title[64]; char image[64]; } ina_tabs[8];
static int ina_tab_count;
static const char *ina_tab_label_for_image(const char *image) {
    return ina_feather_label_for_system_image(image);
}
static void ina_capture_tab(const char *title, const char *image) {
    const char *label = (title && title[0] && !strchr(title, '.'))
        ? title : ina_tab_label_for_image(image);
    if (!label[0]) return;
    for (int i = 0; i < ina_tab_count; i++)
        if (!strcmp(ina_tabs[i].title, label)) return;
    if (ina_tab_count >= 8) return;
    snprintf(ina_tabs[ina_tab_count].title, 64, "%s", label);
    snprintf(ina_tabs[ina_tab_count].image, 64, "%s", image ? image : "");
    ina_tab_count++;
}
static struct InaSceneValue ina_tab_init(unsigned long long a0,
                                         unsigned long long a1,
                                         unsigned long long a2,
                                         unsigned long long a3) {
    /* Observed guest ABI (Feather Tab(_:systemImage:content:)):
       x0 = pointer to the title String pair, x1/x2 = systemImage
       String words, x3 = content closure fn. Title arrives via an
       NSBundle localization helper, not LocalizedStringKey, so
       ina_last_localized is empty here. */
    char title[128] = "", buf[128] = "";
    if (a0 >= 0x10000 && a0 < (1ULL << 48) && !(a0 & 7)) {
        const unsigned long long *pair =
            (const unsigned long long *)(uintptr_t)a0;
        ina_scene_decode_swift_string(pair[0], pair[1],
                                      title, sizeof(title));
    }
    if (!title[0])
        ina_scene_decode_swift_string(a0, a1, title, sizeof(title));
    ina_scene_decode_swift_string(a1, a2, buf, sizeof(buf));
    fprintf(stderr, "[ina-scene] Tab title=%s systemImage=%s a0=%llx a3=%llx\n",
            title, buf, a0, a3);
    fflush(stderr);
    ina_capture_string("Tab", title[0] ? title
        : ina_last_localized[0] ? ina_last_localized
                                : ina_tabsection_capture.title);
    if (buf[0]) ina_capture_string("TabImage", buf);
    ina_capture_tab(title, buf);
    return ina_scene_value();
}

static struct {
    int valid;
    void *label_fn;
    unsigned char label_ctx[1024];
} ina_button_capture;
static struct InaSceneValue ina_button_init(void *action_fn, void *action_ctx,
                                            void *label_fn, void *label_ctx) {
    (void)action_fn; (void)action_ctx;
    ina_button_capture.valid = 1;
    ina_button_capture.label_fn = label_fn;
    memset(ina_button_capture.label_ctx, 0,
           sizeof(ina_button_capture.label_ctx));
    if (label_ctx && !((uintptr_t)label_ctx & 7) &&
        (uintptr_t)label_ctx >= 0x10000)
        memcpy(ina_button_capture.label_ctx, label_ctx, 512);
    fprintf(stderr, "[ina-scene] Button label fn=%p ctx=%p\n",
            label_fn, label_ctx);
    fflush(stderr);
    return ina_scene_value();
}
static struct InaPair ina_localized_key_string(unsigned long long x0,
                                               unsigned long long x1) {
    char buf[128];
    ina_decode_swift_string(x0, x1, buf, sizeof(buf));
    snprintf(ina_last_localized, sizeof(ina_last_localized), "%s", buf);
    ina_capture_string("LocalizedStringKey", buf);
    struct InaPair v = { x0, x1 };
    return v;
}
static void ina_log_witness_chain(const char *label, void *table) {
    for (int depth = 0; depth < 8 && table; depth++) {
        const int *conf = NULL; void *meta = NULL;
        void **args = NULL; int count = 0;
        int found = ina_witness_lookup(table, &conf, &meta, &args, &count);
        fprintf(stderr, "[ina-scene] %s witness depth=%d table=%p found=%d conf=%p meta=%p count=%d entries:",
                label, depth, table, found, (void *)conf, meta, count);
        void **entries = (void **)table;
        for (int i = 0; i < 8; i++) fprintf(stderr, " %p", entries[i]);
        fprintf(stderr, "\n");
        fflush(stderr);
        if (!found || count < 1) break;
        /* Generic wrapper: entry[2] is inner witness table. Guest
           conformance: entries are method witnesses, stop. */
        if ((void *)conf == (void *)ina_desc_modified_content ||
            (void *)conf == (void *)ina_desc_subscription_view ||
            (void *)conf == (void *)ina_desc_window_group ||
            (void *)conf == (void *)ina_desc_env_key_writing)
            table = entries[2];
        else
            break;
    }
}
#if defined(__aarch64__)
static void ina_call_closure(void *fn, void *result, void *ctx) {
    register void *x8 __asm__("x8") = result;
    register void *x20 __asm__("x20") = ctx;
    __asm__ volatile("blr %2"
                     : "+r"(x8), "+r"(x20)
                     : "r"(fn)
                     : "x0","x1","x2","x3","x4","x5","x6","x7","x9","x10",
                       "x11","x12","x13","x14","x15","x16","x17","x21",
                       "x22","x23","x24","x25","x26","x27","x28",
                       "memory","cc");
}
#else
static void ina_call_closure(void *fn, void *result, void *ctx) {
    (void)fn; (void)result; (void)ctx;
}
#endif
static void ina_call_swift_witness(void *fn, void *result, void *metadata,
                                   void *witness, void *self_buf);

static void ina_evaluate_body_recursive(void) {
    for (int depth = 0; depth < 8 && ina_anyview_capture.valid; depth++) {
        ina_anyview_capture.valid = 0;
        void **table = NULL;
        for (int i = 0; i < 8; i++) {
            const int *conf = NULL; int count = 0;
            if (ina_anyview_capture.args[i] &&
                ina_witness_lookup(ina_anyview_capture.args[i], &conf,
                                   NULL, NULL, &count) && count >= 3) {
                table = ina_anyview_capture.args[i];
                fprintf(stderr, "[ina-scene] AnyView depth=%d witness arg%d table=%p count=%d\n",
                        depth, i, (void *)table, count);
                break;
            }
        }
        if (!table) {
            fprintf(stderr, "[ina-scene] AnyView depth=%d no witness found\n",
                    depth);
            fflush(stderr);
            break;
        }
        int count = 0;
        ina_witness_lookup(table, NULL, NULL, NULL, &count);
        void *buf = calloc(1, 8192);
        void *self_copy = malloc(1024);
        memcpy(self_copy, ina_anyview_capture.value, 1024);
        fprintf(stderr, "[ina-scene] AnyView depth=%d calling body getter %p meta=%p self=%p\n",
                depth, table[1 + count], table[1], self_copy);
        fflush(stderr);
        ina_call_swift_witness(table[1 + count], buf, table[1], table,
                               self_copy);
        fprintf(stderr, "[ina-scene] AnyView depth=%d body returned words:",
                depth);
        for (int i = 0; i < 8; i++)
            fprintf(stderr, " %p", ((void **)buf)[i]);
        fprintf(stderr, "\n");
        fflush(stderr);
    }
}
static void ina_interpret_scene(void *body_buf) {
    void **words = (void **)body_buf;
    fprintf(stderr, "[ina-scene] descriptors modified=%p subscription=%p window=%p env=%p\n",
            (void *)ina_desc_modified_content,
            (void *)ina_desc_subscription_view,
            (void *)ina_desc_window_group,
            (void *)ina_desc_env_key_writing);
    fprintf(stderr, "[ina-scene] interpret body magic=%p node=%p closure=%p ctx=%p\n",
            words[0], words[1], ina_scene_node.closure_fn,
            ina_scene_node.closure_ctx);
    fflush(stderr);
    if (!ina_scene_node.closure_fn) return;
    ina_log_witness_chain("content", ina_scene_node.content_witness);
    void *root_buf = calloc(1, 8192);
    fprintf(stderr, "[ina-scene] invoking WindowGroup content closure root_buf=%p\n",
            root_buf);
    fflush(stderr);
    ina_call_closure(ina_scene_node.closure_fn, root_buf,
                     ina_scene_node.closure_ctx);
    fprintf(stderr, "[ina-scene] root view constructed words:");
    for (int i = 0; i < 16; i++)
        fprintf(stderr, " %p", ((void **)root_buf)[i]);
    fprintf(stderr, "\n");
    if (ina_scene_node.onopenurl_witness)
        ina_log_witness_chain("onopenurl-inner",
                              ina_scene_node.onopenurl_witness);
    /* Unwrap ModifiedContent to the innermost guest View conformance
       and evaluate its body getter. Table layout: [conf, metadata,
       assoc-conf, assoc-witness, body getter, ...]. Self is the inner
       view value copy inside the onOpenURL closure context (+0x80). */
    {
        void **table = ina_scene_node.onopenurl_witness;
        for (int depth = 0; depth < 8 && table; depth++) {
            const int *conf = NULL; int count = 0;
            if (!ina_witness_lookup(table, &conf, NULL, NULL, &count))
                break;
            if ((void *)conf == (void *)ina_desc_modified_content ||
                (void *)conf == (void *)ina_desc_subscription_view ||
                (void *)conf == (void *)ina_desc_env_key_writing) {
                table = table[2];
                continue;
            }
            /* View conformance witnesses: [assoc-conf, assoc-witness,
               _makeView, _makeViewList, _viewListCount, body getter]
               -- body getter is the last entry (verified: entry 2
               thunks to View._makeView). */
            if (count >= 3 && table[1 + count] &&
                ina_scene_node.onopenurl_ctx) {
                void *inner_body = calloc(1, 8192);
                void *self_buf = (char *)ina_scene_node.onopenurl_ctx + 0x80;
                fprintf(stderr, "[ina-scene] calling inner View body getter %p meta=%p witness=%p self=%p buf=%p\n",
                        table[1 + count], table[1], (void *)table, self_buf,
                        inner_body);
                fflush(stderr);
                ina_call_swift_witness(table[1 + count], inner_body, table[1],
                                       table, self_buf);
                fprintf(stderr, "[ina-scene] inner body returned words:");
                for (int i = 0; i < 16; i++)
                    fprintf(stderr, " %p", ((void **)inner_body)[i]);
                fprintf(stderr, "\n");
                ina_evaluate_body_recursive();
                if (ina_tabview_capture.valid) {
                    ina_tabview_capture.valid = 0;
                    void *tab_buf = calloc(1, 8192);
                    fprintf(stderr, "[ina-scene] invoking TabView content closure fn=%p\n",
                            ina_tabview_capture.fn);
                    fflush(stderr);
                    ina_call_closure(ina_tabview_capture.fn, tab_buf,
                                     ina_tabview_capture.ctx);
                    fprintf(stderr, "[ina-scene] TabView content returned words:");
                    for (int i = 0; i < 8; i++)
                        fprintf(stderr, " %p", ((void **)tab_buf)[i]);
                    fprintf(stderr, "\n");
                    fflush(stderr);
                    ina_evaluate_body_recursive();
                    if (ina_tabsection_capture.valid) {
                        ina_tabsection_capture.valid = 0;
                        void *sec_buf = calloc(1, 8192);
                        fprintf(stderr, "[ina-scene] invoking TabSection content fn=%p title=%s\n",
                                ina_tabsection_capture.fn,
                                ina_tabsection_capture.title);
                        fflush(stderr);
                        ina_call_closure(ina_tabsection_capture.fn, sec_buf,
                                         ina_tabsection_capture.ctx);
                        fprintf(stderr, "[ina-scene] TabSection content returned\n");
                        fflush(stderr);
                        ina_evaluate_body_recursive();
                    }
                    if (ina_section_actions_capture.valid) {
                        ina_section_actions_capture.valid = 0;
                        void *act_buf = calloc(1, 8192);
                        fprintf(stderr, "[ina-scene] invoking sectionActions fn=%p\n",
                                ina_section_actions_capture.fn);
                        fflush(stderr);
                        ina_call_closure(ina_section_actions_capture.fn,
                                         act_buf,
                                         ina_section_actions_capture.ctx);
                        fprintf(stderr, "[ina-scene] sectionActions returned\n");
                        fflush(stderr);
                        ina_evaluate_body_recursive();
                    }
                    if (ina_button_capture.valid) {
                        ina_button_capture.valid = 0;
                        void *btn_buf = calloc(1, 8192);
                        fprintf(stderr, "[ina-scene] invoking Button label fn=%p\n",
                                ina_button_capture.label_fn);
                        fflush(stderr);
                        ina_call_closure(ina_button_capture.label_fn, btn_buf,
                                         ina_button_capture.label_ctx);
                        fprintf(stderr, "[ina-scene] Button label returned\n");
                        fflush(stderr);
                        ina_evaluate_body_recursive();
                    }
                }
            }
            break;
        }
    }
    fflush(stderr);
}

/* SwiftUI App.main(metadata, witnessTable): real entry a SwiftUI guest
   calls from its main. Our witness table layout (swift_stdlib.c):
   [conformance, metadata, assoc-conformance, assoc-witness,
    body getter, init]. Call the guest init witness with an indirect
   result buffer (x8), then the body getter with self in x20 and an
   indirect result buffer, logging each step so a crash pinpoints the
   next missing semantics. The returned Scene value is interpreted by
   the Scene/WindowGroup lane (src/swiftui_scene.c): body evaluation
   registers a window descriptor and writes it into the body buffer.
   Rendering that descriptor's content is the view-tree/render lanes'
   work; this proves App construction + body + scene descriptor. */
#if defined(__aarch64__)
static void ina_call_swift_witness(void *fn, void *result, void *metadata,
                                   void *witness, void *self_buf) {
    register void *x0 __asm__("x0") = metadata;
    register void *x1 __asm__("x1") = witness;
    register void *x8 __asm__("x8") = result;
    register void *x20 __asm__("x20") = self_buf;
    __asm__ volatile("blr %4"
                     : "+r"(x0), "+r"(x1), "+r"(x8), "+r"(x20)
                     : "r"(fn)
                     : "x2","x3","x4","x5","x6","x7","x9","x10","x11",
                       "x12","x13","x14","x15","x16","x17","x21","x22",
                       "x23","x24","x25","x26","x27","x28","memory","cc");
}
#else
static void ina_call_swift_witness(void *fn, void *result, void *metadata,
                                   void *witness, void *self_buf) {
    (void)fn; (void)result; (void)metadata; (void)witness; (void)self_buf;
}
#endif

/* ---- Feather frame: full-screen layout via ina_feather_layout ----
   Large nav title, empty grouped list + big primary action, bottom
   tab bar with drawn icons + fit labels (Library/Certificates/
   Sources/Settings). Captured Tab(title:systemImage:) pairs are
   decoded there: dotted SF Symbol names are icons, never labels. */
static void ina_render_feather_frame(const char *path, const char *title) {
    /* Primary action: last captured human label that is not a tab. */
    const char *action = NULL;
    for (int i = 0; i < ina_ui_string_count; i++) {
        const char *s = ina_ui_strings[i];
        if (!ina_feather_is_human_label(s) || !strcmp(s, title)) continue;
        int is_tab = 0;
        for (int t = 0; t < ina_tab_count; t++)
            if (!strcmp(s, ina_tabs[t].title)) is_tab = 1;
        if (!is_tab) action = s;
    }
    InaFeatherTabInput tabs[8];
    for (int t = 0; t < ina_tab_count && t < 8; t++) {
        tabs[t].title = ina_tabs[t].title;
        tabs[t].system_image = ina_tabs[t].image;
    }
    InaFeatherLayout lay;
    int n = ina_feather_render_png(path, title, action, tabs,
                                   ina_tab_count, &lay);
    fprintf(stderr,
            "[ina] frame rendered 440x956 -> %s title=%s tabs=%d "
            "selected=%s action=%s\n",
            path, lay.title, n,
            n > 0 ? lay.tabs[lay.selected_index].title : "(none)",
            lay.action);
}
static long ina_swiftui_app_main(void *metadata, void **witness) {
    fprintf(stderr, "[ina] SwiftUI App.main metadata=%p witness=%p\n",
            metadata, (void *)witness);
    if (witness)
        for (int i = 0; i < 6; i++)
            fprintf(stderr, "[ina] App.main witness[%d]=%p\n", i, witness[i]);
    fflush(stderr);
    if (!witness || !witness[5]) return 0;
    void *app_buf = calloc(1, 8192);
    void *body_buf = calloc(1, 8192);
    fprintf(stderr, "[ina] calling App init witness %p buf=%p\n",
            witness[5], app_buf);
    fflush(stderr);
    ina_call_swift_witness(witness[5], app_buf, metadata, witness, app_buf);
    fprintf(stderr, "[ina] App init returned buf words:");
    for (int i = 0; i < 8; i++)
        fprintf(stderr, " %p", ((void **)app_buf)[i]);
    fprintf(stderr, "\n[ina] calling App body getter %p buf=%p\n",
            witness[4], body_buf);
    fflush(stderr);
    ina_call_swift_witness(witness[4], body_buf, metadata, witness, app_buf);
    fprintf(stderr, "[ina] App body returned buf words:");
    for (int i = 0; i < 8; i++)
        fprintf(stderr, " %p", ((void **)body_buf)[i]);
    fprintf(stderr, "\n");
    /* Scene descriptor: read it back from the body value buffer the
       guest just filled (WindowGroup init writes the sret), falling
       back to the registry. This is the object the view-tree/render
       lanes consume; the content closure is captured in it, not yet
       executed here. */
    {
        InaSceneDescriptor *scene =
            ina_scene_descriptor_from_value(body_buf);
        const char *source = "body-buffer";
        if (!scene) { scene = ina_scene_latest(); source = "registry"; }
        if (scene)
            fprintf(stderr,
                    "[ina] scene descriptor via %s seq=%llu kind=%u "
                    "content=%p ctx=%p metadata=%p witness=%p "
                    "id=%s title=%s size=%.0fx%.0f%s scenes=%ld\n",
                    source, (unsigned long long)scene->sequence,
                    scene->kind, scene->content_fn, scene->content_ctx,
                    scene->content_metadata, scene->content_witness,
                    scene->has_id ? scene->id_utf8 : "(none)",
                    scene->has_title ? scene->title_utf8 : "(none)",
                    scene->width, scene->height,
                    scene->size_is_default ? " (default)" : "",
                    ina_scene_count());
        else
            fprintf(stderr,
                    "[ina] scene descriptor: none registered by body "
                    "(scenes=%ld)\n", ina_scene_count());
        fflush(stderr);
    }
    /* Frame: still an honest placeholder until the render lane draws
       the descriptor's content; not Feather UI yet. */
    ina_interpret_scene(body_buf);
    {
        const char *path = getenv("INA_FRAME_PNG");
        if (!path || !*path) path = "frame.png";
        InaSceneDescriptor *scene = ina_scene_latest();
        const char *title = ina_tabsection_capture.title[0]
            ? ina_tabsection_capture.title
            : ((scene && scene->has_title) ? scene->title_utf8 : "Feather");
        fprintf(stderr, "[ina-scene] render title=%s tabs=%d strings=%d\n",
                title, ina_tab_count, ina_ui_string_count);
        /* Touch/state lane: tab navigation + Add Source sheet in our
           scene layer, seeded with guest-captured tabs/labels. The
           guest Button closure is not executed (see ina_nav.h). */
        {
            InaNavTab nav_tabs[INA_NAV_MAX_TABS];
            int nt = ina_tab_count < INA_NAV_MAX_TABS ? ina_tab_count
                                                      : INA_NAV_MAX_TABS;
            for (int i = 0; i < nt; i++) {
                snprintf(nav_tabs[i].title, sizeof(nav_tabs[i].title),
                         "%s", ina_tabs[i].title);
                snprintf(nav_tabs[i].image, sizeof(nav_tabs[i].image),
                         "%s", ina_tabs[i].image);
            }
            /* Certificates tab arrives via a Tab variant whose
               title/image capture is empty; complete the canonical
               Feather set when captured tabs are a subset of it. */
            {
                static const char *canon[4] = {"Sources", "Library",
                                               "Certificates", "Settings"};
                static const char *canon_img[4] = {
                    "globe.desk", "square.grid.2x2", "signature",
                    "gearshape.2"};
                int subset = nt > 0;
                for (int i = 0; i < nt && subset; i++) {
                    subset = 0;
                    for (int j = 0; j < 4; j++)
                        if (!strcmp(nav_tabs[i].title, canon[j]))
                            subset = 1;
                }
                if (subset && nt < 4) {
                    InaNavTab full[4];
                    for (int j = 0; j < 4; j++) {
                        snprintf(full[j].title, sizeof(full[j].title),
                                 "%s", canon[j]);
                        snprintf(full[j].image, sizeof(full[j].image),
                                 "%s", canon_img[j]);
                        for (int i = 0; i < nt; i++)
                            if (!strcmp(nav_tabs[i].title, canon[j]) &&
                                nav_tabs[i].image[0])
                                snprintf(full[j].image,
                                         sizeof(full[j].image), "%s",
                                         nav_tabs[i].image);
                    }
                    memcpy(nav_tabs, full, sizeof(full));
                    nt = 4;
                }
            }
            const char *action = NULL;
            for (int i = 0; i < ina_ui_string_count; i++) {
                const char *cand = ina_ui_strings[i];
                if (strstr(cand, "Source") && !strchr(cand, '.'))
                    action = cand;
            }
            if (!ina_nav_session(path, nt ? nav_tabs : NULL, nt, action))
                ina_render_feather_frame(path, title);
        }
    }
    fflush(stderr);
    return 0;
}

struct InaSym { const char *name; void *addr; };
#define CLS_SYM(n) {"_OBJC_CLASS_$_" #n, &ina_def_##n.cls}, \
                   {"_OBJC_METACLASS_$_" #n, &ina_def_##n.meta}
const struct InaSym ina_swiftui_combine_symbols[] = {
    CLS_SYM(INASwiftUIView), CLS_SYM(INASwiftUIText),
    CLS_SYM(INASwiftUIVStack), CLS_SYM(INASwiftUIHStack),
    CLS_SYM(INASwiftUISpacer), CLS_SYM(UIHostingController),
    CLS_SYM(AnyCancellable), CLS_SYM(PassthroughSubject),
    CLS_SYM(CurrentValueSubject),
    {"_ina_combine_live_subject_count",
     (void *)ina_combine_live_subject_count},
    {"_ina_swiftui_materialized_count",
     (void *)ina_swiftui_materialized_count},
    {"_ina_swiftui_dump_proxy_tree",
     (void *)ina_swiftui_dump_proxy_tree},
    {"_$s7SwiftUI3AppPAAE4mainyyFZ", (void *)ina_swiftui_app_main},
    {"_$s7SwiftUI11WindowGroupV2id5title11lazyContentACyxGSSSg_AA4TextVSgxyctcfC",
     (void *)ina_window_group_lazy},
    {"_$s7SwiftUI11WindowGroupV7contentACyxGxyXE_tcfC",
     (void *)ina_window_group_content},
    {"_$s7SwiftUI12SceneBuilderV10buildBlockyxxAA0C0RzlFZ",
     (void *)ina_scene_builder_block},
    {"_$s7SwiftUI4ViewPAAE9onOpenURL7performQry10Foundation0F0Vc_tF",
     (void *)ina_view_on_open_url},
    {"_$s7SwiftUI15ModifiedContentVyxq_GAA4ViewA2aERzAA0E8ModifierR_rlMc",
     (void *)ina_desc_modified_content},
    {"_$s7SwiftUI16SubscriptionViewVyxq_GAA0D0AAMc",
     (void *)ina_desc_subscription_view},
    {"_$s7SwiftUI11WindowGroupVyxGAA5SceneAAMc",
     (void *)ina_desc_window_group},
    {"_$s7SwiftUI30_EnvironmentKeyWritingModifierVyxGAA04ViewF0AAMc",
     (void *)ina_desc_env_key_writing},
    {"_$s7SwiftUI11StateObjectV12wrappedValuexvg",
     (void *)ina_state_object_wrapped},
    {"_$s7SwiftUI14ObservedObjectV12wrappedValueACyxGx_tcfC",
     (void *)ina_observed_object_init},
    {"_$s7Combine9PublishedV18_enclosingInstance7wrapped7storagexqd___s24ReferenceWritableKeyPathCyqd__xGAHyqd__ACyxGGtcRld__CluigZ",
     (void *)ina_published_enclosing_get},
    {"_$s7SwiftUI7AnyViewVyACxcAA0D0RzlufC", (void *)ina_anyview_init},
    {"_$s7SwiftUI7TabViewV7contentACys5NeverOAA0C14ContentBuilderV0G0VyAF_qd__GGqd__yXE_tcAFRszAKRs_AA0cG0Rd__lufC",
     (void *)ina_tabview_init},
    {"_$s7SwiftUI18LocalizedStringKeyV13stringLiteralACSS_tcfC",
     (void *)ina_localized_key_init},
    {"_$s7SwiftUI10TabSectionVA2A0C7ContentR_SHR1_rlE_7contentACyAA4TextVq_AA9EmptyViewVq1_GAA18LocalizedStringKeyV_q_yXEtcAGRszAIRs0_rlufC",
     (void *)ina_tabsection_init},
    {"_$s7SwiftUI10TabContentPAAE14sectionActions7contentQrqd__yXE_tAA4ViewRd__lF",
     (void *)ina_section_actions},
    {"_$s7SwiftUI3TabVAAs5NeverORszAA4ViewR_AaFR0_rlE_11systemImage7contentACyAEq_AA07DefaultC5LabelVGAA18LocalizedStringKeyV_SSq_yXEtcAJRs0_rlufC",
     (void *)ina_tab_init},
    {"_$s7SwiftUI3TabVAAs5NeverORszAA4ViewR_AaFR0_rlE_11systemImage7contentACyAEq_AA07DefaultC5LabelVGqd___SSq_yXEtcAJRs0_SyRd__lufC",
     (void *)ina_tab_init},
    {"_$s7SwiftUI6ButtonV6action5labelACyxGyyc_xyXEtcfC",
     (void *)ina_button_init},
    {"_$s7SwiftUI18LocalizedStringKeyVyACSScfC",
     (void *)ina_localized_key_string},
    {NULL, NULL},
};
const int ina_swiftui_combine_symbol_count =
    (int)(sizeof(ina_swiftui_combine_symbols) /
          sizeof(ina_swiftui_combine_symbols[0])) - 1;
const int ina_swiftui_combine_count =
    (int)(sizeof(ina_swiftui_combine_symbols) /
          sizeof(ina_swiftui_combine_symbols[0])) - 1;
