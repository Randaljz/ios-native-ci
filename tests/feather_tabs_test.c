/* Host test for Feather tab semantics in src/swiftui_scene.c.
 * Manual run (Makefile intentionally untouched):
 *   cc -O2 -Wall -Wextra -I src tests/feather_tabs_test.c \
 *      src/swiftui_scene.c -pthread -o /tmp/feather_tabs_test
 *   /tmp/feather_tabs_test
 * Covers: Array<Element> decode (byte-enum elements), honest empty
 * data (zeroed FetchRequest value), undecodable shape rejection,
 * and per-element content-closure evaluation counting.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int ina_foreach_decode_array(const void *data_ptr, long *count_out,
                             const unsigned char **elements_out);
long ina_feather_foreach_evaluated_total(void);
/* Entry handler is exercised through the symbol table entry point
   shape used on host: (data, keypath, fn, ctx). */
extern const struct InaSym {
    const char *name;
    void *addr;
} ina_swiftui_scene_symbols[];
extern const int ina_swiftui_scene_symbol_count;

static int failures;
#define CHECK(cond, msg)                                                     \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, msg);     \
            failures++;                                                      \
        } else {                                                             \
            printf("ok %s\n", msg);                                          \
        }                                                                    \
    } while (0)

static unsigned char seen[16];
static int seen_count;
static void fake_content(const void *element, void *scratch, void *ctx) {
    (void)scratch;
    (void)ctx;
    seen[seen_count++] = *(const unsigned char *)element;
}

typedef void (*foreach_fn)(void *, void *, void *, void *);

int main(void) {
    /* Swift Array storage: [metadata][refcount][count][capacity][bytes] */
    uint64_t storage[8] = {0};
    storage[2] = 4; /* count */
    storage[3] = 4; /* capacity */
    unsigned char *elems = (unsigned char *)storage + 32;
    elems[0] = 1; elems[1] = 3; elems[2] = 2; elems[3] = 0;
    void *data = storage;

    long count = -1;
    const unsigned char *out = NULL;
    CHECK(ina_foreach_decode_array(&data, &count, &out) == 1,
          "array decode accepted");
    CHECK(count == 4 && out && out[0] == 1 && out[3] == 0,
          "array count/elements");

    void *empty = NULL; /* zeroed FetchRequest wrappedValue */
    count = -1;
    CHECK(ina_foreach_decode_array(&empty, &count, &out) == 1 &&
              count == 0,
          "empty data decodes as count 0");

    uint64_t bogus[8] = {0};
    bogus[2] = 9999; /* implausible count */
    bogus[3] = 9999;
    void *bogus_data = bogus;
    CHECK(ina_foreach_decode_array(&bogus_data, &count, &out) == 0,
          "implausible shape rejected, not guessed");

    /* Find the ForEach(id:) entry in the scene symbol table and
       drive it like the guest: (data ptr, keypath, fn, ctx). */
    foreach_fn entry = NULL;
    for (int i = 0; i < ina_swiftui_scene_symbol_count; i++)
        if (strstr(ina_swiftui_scene_symbols[i].name, "7ForEachV") &&
            strstr(ina_swiftui_scene_symbols[i].name, "10TabContent"))
            entry = (foreach_fn)ina_swiftui_scene_symbols[i].addr;
    CHECK(entry != NULL, "ForEach TabContent symbol bound in scene table");
    if (entry) {
        long before = ina_feather_foreach_evaluated_total();
        entry(&data, NULL, (void *)fake_content, NULL);
        CHECK(seen_count == 4 && seen[0] == 1 && seen[1] == 3 &&
                  seen[2] == 2 && seen[3] == 0,
              "content evaluated once per real element, in order");
        CHECK(ina_feather_foreach_evaluated_total() == before + 4,
              "evaluated total counts elements");
        seen_count = 0;
        entry(&empty, NULL, (void *)fake_content, NULL);
        CHECK(seen_count == 0, "empty data evaluates zero times");
    }

    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    printf("feather_tabs_test PASS\n");
    return 0;
}
