/* Clean-room internal SwiftUI view-tree model: node storage,
   traversal, flattening, and the deterministic dump a renderer (or a
   test) consumes. See src/ina_swiftui_view_tree.h for the honest
   shape -- this is our own tree, not SwiftUI's Swift ABI, and no
   guest value is read here. No Apple code, headers, or binaries. */
#include "ina_swiftui_view_tree.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct InaSvtNode {
    InaSvtKind kind;
    char *label;   /* owned, never NULL */
    char *detail;  /* owned, never NULL */
    int has_spacing;
    double spacing;
    InaSvtAlignment alignment;
    InaSvtModifier *modifiers;
    size_t modifier_count, modifier_cap;
    InaSvtNode **children; /* owned */
    size_t child_count, child_cap;
    InaSvtNode *parent;    /* borrowed */
};

static const char *const kind_names[INA_SVT_KIND_COUNT] = {
    "Unknown", "EmptyView", "Text", "Image", "Button", "Spacer",
    "Divider", "VStack", "HStack", "ZStack", "Group", "List",
    "NavigationStack", "TabView"
};
static const char *const modifier_names[INA_SVT_MOD_COUNT] = {
    "padding", "frame", "opacity", "foregroundColor", "background",
    "fontSize", "cornerRadius", "hidden", "disabled"
};

const char *ina_svt_kind_name(InaSvtKind kind) {
    if (kind < 0 || kind >= INA_SVT_KIND_COUNT) return "Unknown";
    return kind_names[kind];
}
const char *ina_svt_modifier_name(InaSvtModifierKind kind) {
    if (kind < 0 || kind >= INA_SVT_MOD_COUNT) return "unknown";
    return modifier_names[kind];
}
const char *ina_svt_alignment_name(InaSvtAlignment alignment) {
    switch (alignment) {
    case INA_SVT_ALIGN_LEADING: return "leading";
    case INA_SVT_ALIGN_CENTER: return "center";
    case INA_SVT_ALIGN_TRAILING: return "trailing";
    case INA_SVT_ALIGN_TOP: return "top";
    case INA_SVT_ALIGN_BOTTOM: return "bottom";
    case INA_SVT_ALIGN_BASELINE: return "baseline";
    default: return "unspecified";
    }
}
int ina_svt_is_container(InaSvtKind kind) {
    switch (kind) {
    case INA_SVT_BUTTON: /* label child */
    case INA_SVT_VSTACK: case INA_SVT_HSTACK: case INA_SVT_ZSTACK:
    case INA_SVT_GROUP: case INA_SVT_LIST:
    case INA_SVT_NAVIGATION_STACK: case INA_SVT_TAB_VIEW:
        return 1;
    default:
        return 0;
    }
}

static char *dup_str(const char *s) {
    if (!s) s = "";
    size_t n = strlen(s) + 1;
    char *copy = malloc(n);
    if (copy) memcpy(copy, s, n);
    return copy;
}

InaSvtNode *ina_svt_new(InaSvtKind kind, const char *label) {
    if (kind < 0 || kind >= INA_SVT_KIND_COUNT) kind = INA_SVT_UNKNOWN;
    InaSvtNode *node = calloc(1, sizeof(*node));
    if (!node) return NULL;
    node->kind = kind;
    node->label = dup_str(label);
    node->detail = dup_str("");
    if (!node->label || !node->detail) {
        free(node->label); free(node->detail); free(node);
        return NULL;
    }
    return node;
}
InaSvtNode *ina_svt_text(const char *text) {
    return ina_svt_new(INA_SVT_TEXT, text);
}
InaSvtNode *ina_svt_image(const char *name, const char *system_name) {
    InaSvtNode *node = ina_svt_new(INA_SVT_IMAGE, name);
    if (node && system_name && !ina_svt_set_detail(node, system_name)) {
        ina_svt_free(node);
        return NULL;
    }
    return node;
}
InaSvtNode *ina_svt_button(const char *title) {
    return ina_svt_new(INA_SVT_BUTTON, title);
}
InaSvtNode *ina_svt_spacer(void) {
    return ina_svt_new(INA_SVT_SPACER, NULL);
}
InaSvtNode *ina_svt_container(InaSvtKind kind, double spacing) {
    InaSvtNode *node = ina_svt_new(kind, NULL);
    if (node) ina_svt_set_spacing(node, spacing);
    return node;
}

/* Iterative free: depth is capped at build time, but a renderer must
   never be one deep tree away from a stack overflow. */
void ina_svt_free(InaSvtNode *root) {
    if (!root) return;
    size_t cap = 64, count = 0;
    InaSvtNode **stack = malloc(cap * sizeof(*stack));
    if (!stack) return; /* OOM: leak rather than crash */
    stack[count++] = root;
    while (count > 0) {
        InaSvtNode *node = stack[--count];
        for (size_t i = 0; i < node->child_count; i++) {
            if (count == cap) {
                cap *= 2;
                InaSvtNode **grown = realloc(stack, cap * sizeof(*stack));
                if (!grown) { free(stack); return; }
                stack = grown;
            }
            stack[count++] = node->children[i];
        }
        free(node->label);
        free(node->detail);
        free(node->modifiers);
        free(node->children);
        free(node);
    }
    free(stack);
}

static size_t depth_of(const InaSvtNode *node) {
    size_t depth = 1;
    while (node->parent) { node = node->parent; depth++; }
    return depth;
}

int ina_svt_add_child(InaSvtNode *parent, InaSvtNode *child) {
    if (!parent || !child || child->parent) return 0;
    if (!ina_svt_is_container(parent->kind)) return 0;
    if (parent->child_count >= INA_SVT_MAX_CHILDREN) return 0;
    for (const InaSvtNode *p = parent; p; p = p->parent)
        if (p == child) return 0; /* self / ancestor cycle */
    if (depth_of(parent) + ina_svt_max_depth(child) > INA_SVT_MAX_DEPTH)
        return 0;
    if (parent->child_count == parent->child_cap) {
        size_t cap = parent->child_cap ? parent->child_cap * 2 : 4;
        InaSvtNode **grown = realloc(parent->children,
                                     cap * sizeof(*grown));
        if (!grown) return 0;
        parent->children = grown;
        parent->child_cap = cap;
    }
    parent->children[parent->child_count++] = child;
    child->parent = parent;
    return 1;
}

static int set_str(char **slot, const char *value) {
    char *copy = dup_str(value);
    if (!copy) return 0;
    free(*slot);
    *slot = copy;
    return 1;
}
int ina_svt_set_label(InaSvtNode *node, const char *label) {
    return node ? set_str(&node->label, label) : 0;
}
int ina_svt_set_detail(InaSvtNode *node, const char *detail) {
    return node ? set_str(&node->detail, detail) : 0;
}
void ina_svt_set_spacing(InaSvtNode *node, double spacing) {
    if (!node) return;
    if (spacing < 0.0) { node->has_spacing = 0; node->spacing = 0.0; }
    else { node->has_spacing = 1; node->spacing = spacing; }
}
void ina_svt_set_alignment(InaSvtNode *node, InaSvtAlignment alignment) {
    if (node) node->alignment = alignment;
}
int ina_svt_add_modifier(InaSvtNode *node, InaSvtModifier modifier) {
    if (!node || modifier.kind < 0 || modifier.kind >= INA_SVT_MOD_COUNT)
        return 0;
    if (node->modifier_count >= INA_SVT_MAX_MODIFIERS) return 0;
    if (modifier.kind == INA_SVT_MOD_OPACITY) {
        if (modifier.value < 0.0) modifier.value = 0.0;
        if (modifier.value > 1.0) modifier.value = 1.0;
    }
    if (node->modifier_count == node->modifier_cap) {
        size_t cap = node->modifier_cap ? node->modifier_cap * 2 : 4;
        InaSvtModifier *grown = realloc(node->modifiers,
                                        cap * sizeof(*grown));
        if (!grown) return 0;
        node->modifiers = grown;
        node->modifier_cap = cap;
    }
    node->modifiers[node->modifier_count++] = modifier;
    return 1;
}
static int add_simple(InaSvtNode *node, InaSvtModifierKind kind,
                      double value) {
    InaSvtModifier m = { kind, value, 0.0, 0.0, 0.0, 0.0, 0.0 };
    return ina_svt_add_modifier(node, m);
}
int ina_svt_add_padding(InaSvtNode *node, double points) {
    return add_simple(node, INA_SVT_MOD_PADDING, points < 0.0 ? 0.0 : points);
}
int ina_svt_add_opacity(InaSvtNode *node, double opacity) {
    return add_simple(node, INA_SVT_MOD_OPACITY, opacity);
}
int ina_svt_add_font_size(InaSvtNode *node, double points) {
    return add_simple(node, INA_SVT_MOD_FONT_SIZE, points < 0.0 ? 0.0 : points);
}
int ina_svt_add_foreground(InaSvtNode *node,
                           double r, double g, double b, double a) {
    InaSvtModifier m = { INA_SVT_MOD_FOREGROUND, 0.0, 0.0, r, g, b, a };
    return ina_svt_add_modifier(node, m);
}

/* ---- accessors ---- */
InaSvtKind ina_svt_kind(const InaSvtNode *node) {
    return node ? node->kind : INA_SVT_UNKNOWN;
}
const char *ina_svt_label(const InaSvtNode *node) {
    return node ? node->label : "";
}
const char *ina_svt_detail(const InaSvtNode *node) {
    return node ? node->detail : "";
}
int ina_svt_has_spacing(const InaSvtNode *node) {
    return node ? node->has_spacing : 0;
}
double ina_svt_spacing(const InaSvtNode *node) {
    return node ? node->spacing : 0.0;
}
InaSvtAlignment ina_svt_alignment(const InaSvtNode *node) {
    return node ? node->alignment : INA_SVT_ALIGN_UNSPECIFIED;
}
size_t ina_svt_child_count(const InaSvtNode *node) {
    return node ? node->child_count : 0;
}
const InaSvtNode *ina_svt_child(const InaSvtNode *node, size_t index) {
    if (!node || index >= node->child_count) return NULL;
    return node->children[index];
}
const InaSvtNode *ina_svt_parent(const InaSvtNode *node) {
    return node ? node->parent : NULL;
}
size_t ina_svt_modifier_count(const InaSvtNode *node) {
    return node ? node->modifier_count : 0;
}
const InaSvtModifier *ina_svt_modifier(const InaSvtNode *node, size_t index) {
    if (!node || index >= node->modifier_count) return NULL;
    return &node->modifiers[index];
}

/* ---- traversal: one iterative engine, both orders ---- */
struct Frame { const InaSvtNode *node; size_t depth; size_t next_child; };

static size_t walk(const InaSvtNode *root, InaSvtVisitor visit, void *ctx,
                   int postorder) {
    if (!root || !visit) return 0;
    size_t cap = 64, count = 0, visited = 0;
    struct Frame *stack = malloc(cap * sizeof(*stack));
    if (!stack) return 0;
    stack[count++] = (struct Frame){ root, 0, 0 };
    if (!postorder) {
        if (!visit(root, 0, visited++, ctx)) { free(stack); return visited; }
    }
    while (count > 0) {
        struct Frame *top = &stack[count - 1];
        if (top->next_child < top->node->child_count) {
            const InaSvtNode *child = top->node->children[top->next_child++];
            size_t depth = top->depth + 1;
            if (count == cap) {
                cap *= 2;
                struct Frame *grown = realloc(stack, cap * sizeof(*stack));
                if (!grown) { free(stack); return visited; }
                stack = grown;
            }
            stack[count++] = (struct Frame){ child, depth, 0 };
            if (!postorder &&
                !visit(child, depth, visited++, ctx)) {
                free(stack);
                return visited;
            }
        } else {
            struct Frame done = stack[--count];
            if (postorder &&
                !visit(done.node, done.depth, visited++, ctx)) {
                free(stack);
                return visited;
            }
        }
    }
    free(stack);
    return visited;
}
size_t ina_svt_walk_preorder(const InaSvtNode *root, InaSvtVisitor visit,
                             void *ctx) {
    return walk(root, visit, ctx, 0);
}
size_t ina_svt_walk_postorder(const InaSvtNode *root, InaSvtVisitor visit,
                              void *ctx) {
    return walk(root, visit, ctx, 1);
}

struct CountCtx { size_t nodes, max_depth; InaSvtKind kind; size_t kind_hits; };
static int count_visit(const InaSvtNode *node, size_t depth, size_t index,
                       void *ctx) {
    (void)index;
    struct CountCtx *c = ctx;
    c->nodes++;
    if (depth + 1 > c->max_depth) c->max_depth = depth + 1;
    if (node->kind == c->kind) c->kind_hits++;
    return 1;
}
static struct CountCtx measure(const InaSvtNode *root) {
    struct CountCtx c = { 0, 0, INA_SVT_UNKNOWN, 0 };
    ina_svt_walk_preorder(root, count_visit, &c);
    return c;
}
size_t ina_svt_count(const InaSvtNode *root) { return measure(root).nodes; }
size_t ina_svt_max_depth(const InaSvtNode *root) {
    return measure(root).max_depth;
}
size_t ina_svt_count_kind(const InaSvtNode *root, InaSvtKind kind) {
    struct CountCtx c = { 0, 0, kind, 0 };
    ina_svt_walk_preorder(root, count_visit, &c);
    return c.kind_hits;
}

InaSvtFlatEntry *ina_svt_flatten(const InaSvtNode *root, size_t *out_count) {
    if (out_count) *out_count = 0;
    if (!root) return NULL;
    size_t total = ina_svt_count(root);
    InaSvtFlatEntry *flat = malloc(total * sizeof(*flat));
    if (!flat) return NULL;
    /* Preorder with explicit parent indices; children pushed in
       reverse so they pop in insertion order. */
    struct Item { const InaSvtNode *node; long parent; size_t depth;
                  size_t child_index; };
    size_t cap = 64, count = 0, emitted = 0;
    struct Item *stack = malloc(cap * sizeof(*stack));
    if (!stack) { free(flat); return NULL; }
    stack[count++] = (struct Item){ root, -1, 0, 0 };
    while (count > 0) {
        struct Item item = stack[--count];
        long my_index = (long)emitted;
        flat[emitted++] = (InaSvtFlatEntry){ item.node, item.parent,
                                             item.depth, item.child_index };
        for (size_t i = item.node->child_count; i-- > 0; ) {
            if (count == cap) {
                cap *= 2;
                struct Item *grown = realloc(stack, cap * sizeof(*stack));
                if (!grown) { free(stack); free(flat); return NULL; }
                stack = grown;
            }
            stack[count++] = (struct Item){ item.node->children[i], my_index,
                                            item.depth + 1, i };
        }
    }
    free(stack);
    if (out_count) *out_count = emitted;
    return flat;
}

/* ---- deterministic dump ---- */
struct Buffer { char *data; size_t len, cap; int oom; };
static void buf_add(struct Buffer *b, const char *s, size_t n) {
    if (b->oom) return;
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        while (b->len + n + 1 > cap) cap *= 2;
        char *grown = realloc(b->data, cap);
        if (!grown) { b->oom = 1; return; }
        b->data = grown;
        b->cap = cap;
    }
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}
static void buf_puts(struct Buffer *b, const char *s) {
    buf_add(b, s, strlen(s));
}
static void buf_fmt(struct Buffer *b, const char *fmt, ...) {
    char tmp[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    buf_puts(b, tmp);
}
/* Fixed 3 decimals, trailing zeros trimmed, -0 normalized: same value
   always prints the same bytes regardless of locale (we never call
   setlocale, so the decimal point is '.'). */
static void buf_num(struct Buffer *b, double value) {
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%.3f", value);
    size_t n = strlen(tmp);
    while (n > 0 && tmp[n - 1] == '0') tmp[--n] = '\0';
    if (n > 0 && tmp[n - 1] == '.') tmp[--n] = '\0';
    if (strcmp(tmp, "-0") == 0) strcpy(tmp, "0");
    buf_puts(b, tmp);
}
static void buf_escaped(struct Buffer *b, const char *s) {
    buf_puts(b, "\"");
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '"' || *p == '\\') {
            char esc[2] = { '\\', (char)*p };
            buf_add(b, esc, 2);
        } else if (*p == '\n') buf_puts(b, "\\n");
        else if (*p == '\r') buf_puts(b, "\\r");
        else if (*p == '\t') buf_puts(b, "\\t");
        else if (*p < 0x20 || *p == 0x7f) buf_fmt(b, "\\x%02x", *p);
        else buf_add(b, (const char *)p, 1); /* UTF-8 passes through */
    }
    buf_puts(b, "\"");
}
static void dump_modifier(struct Buffer *b, const InaSvtModifier *m) {
    buf_puts(b, ina_svt_modifier_name(m->kind));
    buf_puts(b, "(");
    switch (m->kind) {
    case INA_SVT_MOD_FRAME:
        buf_num(b, m->value); buf_puts(b, "x"); buf_num(b, m->value2);
        break;
    case INA_SVT_MOD_FOREGROUND:
    case INA_SVT_MOD_BACKGROUND:
        buf_num(b, m->r); buf_puts(b, ",");
        buf_num(b, m->g); buf_puts(b, ",");
        buf_num(b, m->b); buf_puts(b, ",");
        buf_num(b, m->a);
        break;
    case INA_SVT_MOD_HIDDEN:
    case INA_SVT_MOD_DISABLED:
        buf_puts(b, m->value != 0.0 ? "true" : "false");
        break;
    default:
        buf_num(b, m->value);
        break;
    }
    buf_puts(b, ")");
}
struct DumpCtx { struct Buffer *buf; };
static int dump_visit(const InaSvtNode *node, size_t depth, size_t index,
                      void *ctx) {
    (void)index;
    struct Buffer *b = ((struct DumpCtx *)ctx)->buf;
    for (size_t i = 0; i < depth; i++) buf_puts(b, "  ");
    buf_puts(b, ina_svt_kind_name(node->kind));
    if (node->label[0]) {
        buf_puts(b, " label=");
        buf_escaped(b, node->label);
    }
    if (node->detail[0]) {
        buf_puts(b, " detail=");
        buf_escaped(b, node->detail);
    }
    if (node->has_spacing) {
        buf_puts(b, " spacing=");
        buf_num(b, node->spacing);
    }
    if (node->alignment != INA_SVT_ALIGN_UNSPECIFIED)
        buf_fmt(b, " align=%s", ina_svt_alignment_name(node->alignment));
    if (node->modifier_count > 0) {
        buf_puts(b, " mods=[");
        for (size_t i = 0; i < node->modifier_count; i++) {
            if (i > 0) buf_puts(b, " ");
            dump_modifier(b, &node->modifiers[i]);
        }
        buf_puts(b, "]");
    }
    buf_fmt(b, " children=%zu\n", node->child_count);
    return !b->oom;
}
char *ina_svt_dump(const InaSvtNode *root) {
    if (!root) return NULL;
    struct Buffer b = { NULL, 0, 0, 0 };
    buf_fmt(&b, "ina-swiftui-tree/1 nodes=%zu depth=%zu\n",
            ina_svt_count(root), ina_svt_max_depth(root));
    struct DumpCtx ctx = { &b };
    ina_svt_walk_preorder(root, dump_visit, &ctx);
    if (b.oom) { free(b.data); return NULL; }
    return b.data;
}
