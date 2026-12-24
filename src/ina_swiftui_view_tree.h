/* Clean-room internal SwiftUI view-tree model. Written by us; no
   Apple code, headers, or binaries.
 *
 * HONEST SHAPE: this is the runtime's own renderer-facing tree, NOT
 * SwiftUI's Swift ABI. Real SwiftUI views are generic Swift value
 * types whose layout we have not proven, so nothing here claims to
 * read a guest Swift value. Nodes are built by our own code (today:
 * the bridge from the Objective-C INASwiftUIView proxies in
 * src/swiftui_view_tree_bridge.c, which only knows the five proxy
 * kinds that already exist; later: whatever Swift-side interpretation
 * is actually proven). Kinds beyond the proxy set (ZStack, Image,
 * Button, List, NavigationStack, TabView, Group, Divider) exist in
 * the model so a renderer can be written against one stable shape,
 * but no guest path constructs them yet -- do not read their presence
 * as guest compatibility.
 *
 * A node owns its label/detail strings, its ordered modifier list,
 * and its children (insertion order is render order; for ZStack and
 * TabView that order is back-to-front / tab order). Modifiers are
 * stored in application order on the node they were applied to
 * (first applied first), duplicates kept, because order is semantic
 * (padding then background != background then padding).
 *
 * Ownership: ina_svt_add_child() takes ownership of the child on
 * success only. ina_svt_free() frees a whole tree. Accessors return
 * borrowed pointers valid until the tree is mutated or freed.
 * Not thread-safe; build and walk on one thread, like the proxies. */
#ifndef INA_SWIFTUI_VIEW_TREE_H
#define INA_SWIFTUI_VIEW_TREE_H
#include <stddef.h>

typedef enum {
    INA_SVT_UNKNOWN = 0,
    INA_SVT_EMPTY,
    INA_SVT_TEXT,            /* leaf; label = text */
    INA_SVT_IMAGE,           /* leaf; label = name, detail = system name */
    INA_SVT_BUTTON,          /* label = title; optional label child */
    INA_SVT_SPACER,          /* leaf */
    INA_SVT_DIVIDER,         /* leaf */
    INA_SVT_VSTACK,          /* container; spacing/alignment apply */
    INA_SVT_HSTACK,          /* container; spacing/alignment apply */
    INA_SVT_ZSTACK,          /* container; children back-to-front */
    INA_SVT_GROUP,           /* container; transparent grouping */
    INA_SVT_LIST,            /* container; children are rows/sections */
    INA_SVT_NAVIGATION_STACK,/* container; first child is root content */
    INA_SVT_TAB_VIEW,        /* container; children are tabs, in order */
    INA_SVT_KIND_COUNT
} InaSvtKind;

/* Alignment is one axis-agnostic value; which axis it constrains is
   the container's business (VStack: horizontal, HStack: vertical,
   ZStack: both). UNSPECIFIED means "renderer default". */
typedef enum {
    INA_SVT_ALIGN_UNSPECIFIED = 0,
    INA_SVT_ALIGN_LEADING,
    INA_SVT_ALIGN_CENTER,
    INA_SVT_ALIGN_TRAILING,
    INA_SVT_ALIGN_TOP,
    INA_SVT_ALIGN_BOTTOM,
    INA_SVT_ALIGN_BASELINE
} InaSvtAlignment;

typedef enum {
    INA_SVT_MOD_PADDING = 0, /* value = points, uniform */
    INA_SVT_MOD_FRAME,       /* value = width, value2 = height; <0 unset */
    INA_SVT_MOD_OPACITY,     /* value = 0..1 */
    INA_SVT_MOD_FOREGROUND,  /* rgba */
    INA_SVT_MOD_BACKGROUND,  /* rgba */
    INA_SVT_MOD_FONT_SIZE,   /* value = points */
    INA_SVT_MOD_CORNER_RADIUS, /* value = points */
    INA_SVT_MOD_HIDDEN,      /* value != 0 */
    INA_SVT_MOD_DISABLED,    /* value != 0 */
    INA_SVT_MOD_COUNT
} InaSvtModifierKind;

typedef struct {
    InaSvtModifierKind kind;
    double value, value2;
    double r, g, b, a; /* foreground/background only; else 0 */
} InaSvtModifier;

typedef struct InaSvtNode InaSvtNode;

/* Limits: a tree deeper/larger than this is refused at add time so
   traversal and dump stay bounded whatever builds the tree. */
#define INA_SVT_MAX_DEPTH 128
#define INA_SVT_MAX_CHILDREN 1024
#define INA_SVT_MAX_MODIFIERS 64

/* ---- construction (all return NULL on allocation failure) ---- */
InaSvtNode *ina_svt_new(InaSvtKind kind, const char *label);
InaSvtNode *ina_svt_text(const char *text);
InaSvtNode *ina_svt_image(const char *name, const char *system_name);
InaSvtNode *ina_svt_button(const char *title);
InaSvtNode *ina_svt_spacer(void);
InaSvtNode *ina_svt_container(InaSvtKind kind, double spacing);
void ina_svt_free(InaSvtNode *root); /* NULL-safe, whole subtree */

/* Returns 1 and takes ownership of child, or 0 (child still caller's)
   for: NULL, leaf parent, self/ancestor cycle, child already has a
   parent, child/modifier/depth limits exceeded. */
int ina_svt_add_child(InaSvtNode *parent, InaSvtNode *child);
int ina_svt_set_label(InaSvtNode *node, const char *label);
int ina_svt_set_detail(InaSvtNode *node, const char *detail);
void ina_svt_set_spacing(InaSvtNode *node, double spacing); /* <0 unsets */
void ina_svt_set_alignment(InaSvtNode *node, InaSvtAlignment alignment);
/* Appends in application order. Returns 0 at the modifier limit. */
int ina_svt_add_modifier(InaSvtNode *node, InaSvtModifier modifier);
int ina_svt_add_padding(InaSvtNode *node, double points);
int ina_svt_add_opacity(InaSvtNode *node, double opacity);
int ina_svt_add_font_size(InaSvtNode *node, double points);
int ina_svt_add_foreground(InaSvtNode *node,
                           double r, double g, double b, double a);

/* ---- accessors (borrowed) ---- */
InaSvtKind ina_svt_kind(const InaSvtNode *node);
const char *ina_svt_kind_name(InaSvtKind kind); /* "VStack", ... */
int ina_svt_is_container(InaSvtKind kind);
const char *ina_svt_label(const InaSvtNode *node);  /* never NULL */
const char *ina_svt_detail(const InaSvtNode *node); /* never NULL */
int ina_svt_has_spacing(const InaSvtNode *node);
double ina_svt_spacing(const InaSvtNode *node);
InaSvtAlignment ina_svt_alignment(const InaSvtNode *node);
const char *ina_svt_alignment_name(InaSvtAlignment alignment);
size_t ina_svt_child_count(const InaSvtNode *node);
const InaSvtNode *ina_svt_child(const InaSvtNode *node, size_t index);
const InaSvtNode *ina_svt_parent(const InaSvtNode *node);
size_t ina_svt_modifier_count(const InaSvtNode *node);
const InaSvtModifier *ina_svt_modifier(const InaSvtNode *node, size_t index);
const char *ina_svt_modifier_name(InaSvtModifierKind kind);

/* ---- whole-tree queries / traversal ---- */
size_t ina_svt_count(const InaSvtNode *root);       /* nodes, root incl. */
size_t ina_svt_max_depth(const InaSvtNode *root);   /* root alone = 1 */
size_t ina_svt_count_kind(const InaSvtNode *root, InaSvtKind kind);

/* Visitor: return 1 to continue, 0 to stop early. depth is 0-based,
   index is the node's preorder position. Children are visited in
   insertion order, so both walks are deterministic. */
typedef int (*InaSvtVisitor)(const InaSvtNode *node, size_t depth,
                             size_t index, void *ctx);
size_t ina_svt_walk_preorder(const InaSvtNode *root, InaSvtVisitor visit,
                             void *ctx);  /* returns nodes visited */
size_t ina_svt_walk_postorder(const InaSvtNode *root, InaSvtVisitor visit,
                              void *ctx);

/* Flat preorder view for a renderer: entry i's parent_index < i
   (except root, -1), so one forward pass can lay out parents before
   children. Caller frees the array (nodes stay owned by the tree). */
typedef struct {
    const InaSvtNode *node;
    long parent_index;
    size_t depth;
    size_t child_index; /* position within its parent; root = 0 */
} InaSvtFlatEntry;
InaSvtFlatEntry *ina_svt_flatten(const InaSvtNode *root, size_t *out_count);

/* Deterministic text dump, format "ina-swiftui-tree/1" (documented in
   docs/SWIFTUI-VIEW-TREE.md). Same tree -> same bytes: no addresses,
   no locale-dependent numbers. Caller frees. NULL on OOM/NULL root. */
char *ina_svt_dump(const InaSvtNode *root);

/* Bridge from the existing Objective-C proxies (Empty/Text/VStack/
   HStack/Spacer only -- the kinds that exist today). `proxy` is an
   INASwiftUIView*; anything else returns NULL. Implemented in
   src/swiftui_view_tree_bridge.c; declared here so a renderer lane
   has one header to include. */
InaSvtNode *ina_svt_from_proxy(void *proxy);

#endif
