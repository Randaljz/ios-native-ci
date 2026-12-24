/* Bridge: existing Objective-C SwiftUI proxies -> internal view tree.
   Written by us; no Apple code, headers, or binaries.
 *
 * Reads a proxy only through the messages guest/ina_swiftui_combine.h
 * already publishes (ina_kind, ina_childCount, ina_childAtIndex:,
 * text, spacing, ina_padding), so this file invents no ABI and does
 * not depend on the proxy's ivar layout. Only the five proxy kinds
 * that exist today map across (Empty/Text/VStack/HStack/Spacer);
 * anything else becomes an Unknown node rather than a guess.
 * fontSize/foregroundColor have no proxy getter, so they are NOT
 * carried over -- a renderer must not assume they survived the bridge
 * until the proxy grows getters. Padding becomes a padding modifier,
 * preserving the model's "modifiers in application order" rule for
 * the one modifier the proxy can report. */
#include "ina_internal.h"
#include "ina_swiftui_view_tree.h"
#include <stddef.h>

/* Proxy kind values, mirrored from guest/ina_swiftui_combine.h. */
enum {
    PROXY_EMPTY = 0, PROXY_TEXT = 1, PROXY_VSTACK = 2,
    PROXY_HSTACK = 3, PROXY_SPACER = 4
};

static void *msg0(void *obj, const char *sel) {
    if (!obj) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    return imp ? imp(obj, (void *)sel) : NULL;
}
static long msg_long(void *obj, const char *sel) {
    return (long)(uintptr_t)msg0(obj, sel);
}
static double msg_double(void *obj, const char *sel) {
    if (!obj) return 0.0;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    if (!imp) return 0.0;
    double (*fn)(void *, void *);
    *(void **)&fn = (void *)imp;
    return fn(obj, (void *)sel);
}
static void *msg_at(void *obj, long index) {
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, "ina_childAtIndex:");
    if (!imp) return NULL;
    void *(*fn)(void *, void *, long);
    *(void **)&fn = (void *)imp;
    return fn(obj, (void *)"ina_childAtIndex:", index);
}

static InaSvtNode *convert(void *proxy, int depth) {
    if (!proxy || depth > INA_SVT_MAX_DEPTH) return NULL;
    InaSvtKind kind;
    switch (msg_long(proxy, "ina_kind")) {
    case PROXY_EMPTY: kind = INA_SVT_EMPTY; break;
    case PROXY_TEXT: kind = INA_SVT_TEXT; break;
    case PROXY_VSTACK: kind = INA_SVT_VSTACK; break;
    case PROXY_HSTACK: kind = INA_SVT_HSTACK; break;
    case PROXY_SPACER: kind = INA_SVT_SPACER; break;
    default: kind = INA_SVT_UNKNOWN; break;
    }
    const char *label = NULL;
    if (kind == INA_SVT_TEXT) {
        void *text = msg0(proxy, "text");
        if (text) label = ina_nsstring_utf8(text);
    }
    InaSvtNode *node = ina_svt_new(kind, label);
    if (!node) return NULL;
    if (kind == INA_SVT_VSTACK || kind == INA_SVT_HSTACK)
        ina_svt_set_spacing(node, msg_double(proxy, "spacing"));
    double padding = msg_double(proxy, "ina_padding");
    if (padding > 0.0) ina_svt_add_padding(node, padding);
    long children = msg_long(proxy, "ina_childCount");
    for (long i = 0; i < children; i++) {
        InaSvtNode *child = convert(msg_at(proxy, i), depth + 1);
        if (!child) continue;
        if (!ina_svt_add_child(node, child)) ina_svt_free(child);
    }
    return node;
}

InaSvtNode *ina_svt_from_proxy(void *proxy) {
    if (!proxy) return NULL;
    InaClass *base = ina_class_named("INASwiftUIView");
    if (!base || !ina_is_kind_of(proxy, base)) return NULL;
    return convert(proxy, 1);
}

/* Guest-visible probe: deterministic dump of a proxy tree, borrowed
   static buffer (overwritten by the next call, truncated at 8 KiB).
   Lets a guest test prove proxy -> model -> dump end to end without
   exposing the model struct across the guest boundary. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
const char *ina_swiftui_dump_proxy_tree(void *proxy) {
    static char buffer[8192];
    InaSvtNode *tree = ina_svt_from_proxy(proxy);
    if (!tree) return "";
    char *dump = ina_svt_dump(tree);
    ina_svt_free(tree);
    if (!dump) return "";
    snprintf(buffer, sizeof(buffer), "%s", dump);
    free(dump);
    return buffer;
}
