/* Host unit test for the internal SwiftUI view-tree model
   (src/swiftui_view_tree.c). Pure C, runs on any host:
     cc -O2 -Wall -Wextra -o /tmp/svt-test \
         tests/swiftui_view_tree_test.c src/swiftui_view_tree.c
   It proves the model/traversal/dump only -- no guest SwiftUI ABI is
   exercised here, because none is claimed. */
#include "../src/ina_swiftui_view_tree.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond) do { \
    if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
                   failures++; } \
} while (0)

static InaSvtNode *must(InaSvtNode *node) {
    if (!node) { printf("FAIL: allocation returned NULL\n"); exit(1); }
    return node;
}
static void add(InaSvtNode *parent, InaSvtNode *child) {
    if (!ina_svt_add_child(parent, child)) {
        printf("FAIL: add_child %s -> %s refused\n",
               ina_svt_kind_name(ina_svt_kind(child)),
               ina_svt_kind_name(ina_svt_kind(parent)));
        exit(1);
    }
}

/* TabView
     NavigationStack
       List
         Text "Satu"
         HStack(spacing=4) [Image(system=star), Text "Dua"]
         Button "Tekan"
     ZStack [VStack(spacing=8,align=leading) [Text "Halo", Spacer],
             Text "Overlay"]                                        */
static InaSvtNode *build_sample(void) {
    InaSvtNode *tabs = must(ina_svt_container(INA_SVT_TAB_VIEW, -1));
    InaSvtNode *nav = must(ina_svt_container(INA_SVT_NAVIGATION_STACK, -1));
    InaSvtNode *list = must(ina_svt_container(INA_SVT_LIST, -1));
    add(list, must(ina_svt_text("Satu")));
    InaSvtNode *row = must(ina_svt_container(INA_SVT_HSTACK, 4));
    add(row, must(ina_svt_image(NULL, "star")));
    InaSvtNode *dua = must(ina_svt_text("Dua"));
    CHECK(ina_svt_add_padding(dua, 8));
    CHECK(ina_svt_add_opacity(dua, 1.5)); /* clamps to 1 */
    CHECK(ina_svt_add_font_size(dua, 20));
    add(row, dua);
    add(list, row);
    add(list, must(ina_svt_button("Tekan")));
    add(nav, list);
    add(tabs, nav);

    InaSvtNode *z = must(ina_svt_container(INA_SVT_ZSTACK, -1));
    InaSvtNode *v = must(ina_svt_container(INA_SVT_VSTACK, 8));
    ina_svt_set_alignment(v, INA_SVT_ALIGN_LEADING);
    add(v, must(ina_svt_text("Halo")));
    add(v, must(ina_svt_spacer()));
    add(z, v);
    add(z, must(ina_svt_text("Overlay")));
    add(tabs, z);
    return tabs;
}

struct Seq { char buf[1024]; size_t len; };
static int seq_visit(const InaSvtNode *node, size_t depth, size_t index,
                     void *ctx) {
    (void)depth; (void)index;
    struct Seq *seq = ctx;
    const char *name = ina_svt_kind_name(ina_svt_kind(node));
    size_t n = strlen(name);
    if (seq->len + n + 2 < sizeof(seq->buf)) {
        if (seq->len) seq->buf[seq->len++] = ',';
        memcpy(seq->buf + seq->len, name, n + 1);
        seq->len += n;
    }
    return 1;
}
static int stop_at_3(const InaSvtNode *node, size_t depth, size_t index,
                     void *ctx) {
    (void)node; (void)depth; (void)ctx;
    return index < 2; /* stop after the 3rd visit */
}

int main(void) {
    InaSvtNode *root = build_sample();

    /* counts / depth / kinds: 13 nodes, deepest Text "Dua" at depth 5 */
    CHECK(ina_svt_count(root) == 13);
    CHECK(ina_svt_max_depth(root) == 5);
    CHECK(ina_svt_count_kind(root, INA_SVT_TEXT) == 4);
    CHECK(ina_svt_count_kind(root, INA_SVT_VSTACK) == 1);
    CHECK(ina_svt_count_kind(root, INA_SVT_TAB_VIEW) == 1);
    CHECK(ina_svt_count_kind(root, INA_SVT_GROUP) == 0);
    CHECK(ina_svt_child_count(root) == 2);
    CHECK(ina_svt_parent(root) == NULL);

    /* preorder = insertion order, parents before children */
    struct Seq pre = { "", 0 };
    CHECK(ina_svt_walk_preorder(root, seq_visit, &pre) == 13);
    CHECK(strcmp(pre.buf,
        "TabView,NavigationStack,List,Text,HStack,Image,Text,Button,"
        "ZStack,VStack,Text,Spacer,Text") == 0);
    /* postorder = children before parents, same sibling order */
    struct Seq post = { "", 0 };
    CHECK(ina_svt_walk_postorder(root, seq_visit, &post) == 13);
    CHECK(strcmp(post.buf,
        "Text,Image,Text,HStack,Button,List,NavigationStack,"
        "Text,Spacer,VStack,Text,ZStack,TabView") == 0);
    /* early stop honoured */
    CHECK(ina_svt_walk_preorder(root, stop_at_3, NULL) == 3);

    /* flatten: parent_index always points backwards, depths exact */
    size_t flat_count = 0;
    InaSvtFlatEntry *flat = ina_svt_flatten(root, &flat_count);
    CHECK(flat != NULL && flat_count == 13);
    if (flat) {
        CHECK(flat[0].parent_index == -1 && flat[0].depth == 0);
        for (size_t i = 1; i < flat_count; i++)
            CHECK(flat[i].parent_index >= 0 &&
                  (size_t)flat[i].parent_index < i);
        /* "Dua" is preorder index 6, child 1 of HStack (index 4) */
        CHECK(strcmp(ina_svt_label(flat[6].node), "Dua") == 0);
        CHECK(flat[6].parent_index == 4 && flat[6].depth == 4 &&
              flat[6].child_index == 1);
        free(flat);
    }

    /* modifiers: application order kept, opacity clamped */
    const InaSvtNode *dua = ina_svt_child(
        ina_svt_child(ina_svt_child(ina_svt_child(root, 0), 0), 1), 1);
    CHECK(dua != NULL && ina_svt_modifier_count(dua) == 3);
    if (dua && ina_svt_modifier_count(dua) == 3) {
        CHECK(ina_svt_modifier(dua, 0)->kind == INA_SVT_MOD_PADDING);
        CHECK(ina_svt_modifier(dua, 0)->value == 8.0);
        CHECK(ina_svt_modifier(dua, 1)->kind == INA_SVT_MOD_OPACITY);
        CHECK(ina_svt_modifier(dua, 1)->value == 1.0);
        CHECK(ina_svt_modifier(dua, 2)->kind == INA_SVT_MOD_FONT_SIZE);
        CHECK(ina_svt_modifier(dua, 2)->value == 20.0);
    }

    /* deterministic dump: exact bytes, twice */
    const char *expected =
        "ina-swiftui-tree/1 nodes=13 depth=5\n"
        "TabView children=2\n"
        "  NavigationStack children=1\n"
        "    List children=3\n"
        "      Text label=\"Satu\" children=0\n"
        "      HStack spacing=4 children=2\n"
        "        Image detail=\"star\" children=0\n"
        "        Text label=\"Dua\" mods=[padding(8) opacity(1) "
        "fontSize(20)] children=0\n"
        "      Button label=\"Tekan\" children=0\n"
        "  ZStack children=2\n"
        "    VStack spacing=8 align=leading children=2\n"
        "      Text label=\"Halo\" children=0\n"
        "      Spacer children=0\n"
        "    Text label=\"Overlay\" children=0\n";
    char *dump1 = ina_svt_dump(root);
    char *dump2 = ina_svt_dump(root);
    CHECK(dump1 && strcmp(dump1, expected) == 0);
    if (dump1 && strcmp(dump1, expected) != 0)
        printf("dump was:\n%s", dump1);
    CHECK(dump1 && dump2 && strcmp(dump1, dump2) == 0);
    free(dump1); free(dump2);
    ina_svt_free(root);

    /* escaping: quotes, backslash, newline, control byte */
    InaSvtNode *esc = must(ina_svt_text("a\"b\\c\nd\x01" "e"));
    char *esc_dump = ina_svt_dump(esc);
    CHECK(esc_dump && strstr(esc_dump,
          "label=\"a\\\"b\\\\c\\nd\\x01e\"") != NULL);
    free(esc_dump);
    ina_svt_free(esc);

    /* refusals: leaf parent, cycle, re-parenting */
    InaSvtNode *leaf = must(ina_svt_text("leaf"));
    InaSvtNode *orphan = must(ina_svt_text("orphan"));
    CHECK(ina_svt_add_child(leaf, orphan) == 0);
    ina_svt_free(orphan);
    InaSvtNode *a = must(ina_svt_container(INA_SVT_GROUP, -1));
    InaSvtNode *b = must(ina_svt_container(INA_SVT_GROUP, -1));
    add(a, b);
    CHECK(ina_svt_add_child(b, a) == 0);       /* ancestor cycle */
    CHECK(ina_svt_add_child(a, b) == 0);       /* already parented */
    CHECK(ina_svt_add_child(a, a) == 0);       /* self */
    ina_svt_free(a);
    ina_svt_free(leaf);

    /* depth limit: chain of containers stops at INA_SVT_MAX_DEPTH */
    InaSvtNode *chain = must(ina_svt_container(INA_SVT_GROUP, -1));
    InaSvtNode *tail = chain;
    int added = 1;
    for (;;) {
        InaSvtNode *next = must(ina_svt_container(INA_SVT_GROUP, -1));
        if (!ina_svt_add_child(tail, next)) { ina_svt_free(next); break; }
        tail = next;
        added++;
    }
    CHECK(added == INA_SVT_MAX_DEPTH);
    CHECK(ina_svt_max_depth(chain) == INA_SVT_MAX_DEPTH);
    ina_svt_free(chain);

    /* NULL safety */
    CHECK(ina_svt_count(NULL) == 0);
    CHECK(ina_svt_dump(NULL) == NULL);
    ina_svt_free(NULL);

    if (failures) { printf("SVT FAIL failures=%d\n", failures); return 1; }
    printf("SVT PASS nodes=13 depth=5 kinds=10 preorder+postorder+"
           "flatten+dump+modifiers+limits\n");
    return 0;
}
