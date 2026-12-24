/* Host unit test for src/swiftui_common.c (common SwiftUI/AppIntents).
   Links only that file plus a fake ina_fake_metadata; checks table
   shape, distinct descriptor storage, tag/zero/env semantics that
   do not need arm64 sret/self registers. */
#include <stdio.h>
#include <string.h>

struct InaSym { const char *name; void *addr; };
extern const struct InaSym ina_swiftui_common_symbols[];
extern const int ina_swiftui_common_symbol_count;

static char fake_meta_storage[64];
void *ina_fake_metadata(const char *name) {
    (void)name;
    return fake_meta_storage;
}

struct Pair { long x0; long x1; };
typedef struct Pair (*Fn)(long, long, long, long, double, double, double);

static int failures;
#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        failures++; \
    } \
} while (0)

static void *lookup(const char *name) {
    for (int i = 0; i < ina_swiftui_common_symbol_count; i++)
        if (!strcmp(ina_swiftui_common_symbols[i].name, name))
            return ina_swiftui_common_symbols[i].addr;
    return NULL;
}

int main(void) {
    CHECK(ina_swiftui_common_symbol_count == 907);
    CHECK(ina_swiftui_common_symbols[ina_swiftui_common_symbol_count].name
          == NULL);

    /* Every row: SwiftUI/AppIntents only, non-NULL, unique name. */
    for (int i = 0; i < ina_swiftui_common_symbol_count; i++) {
        const char *n = ina_swiftui_common_symbols[i].name;
        CHECK(n && ina_swiftui_common_symbols[i].addr);
        CHECK(strstr(n, "7SwiftUI") || strstr(n, "10AppIntents"));
        for (int j = i + 1; j < ina_swiftui_common_symbol_count; j++)
            CHECK(strcmp(n, ina_swiftui_common_symbols[j].name) != 0);
    }

    /* Descriptor storage is distinct per symbol and zeroed. */
    void *mp = lookup("_$s7SwiftUI13PreferenceKeyMp");
    void *mp2 = lookup("_$s7SwiftUI14EnvironmentKeyMp");
    CHECK(mp && mp2 && mp != mp2);
    CHECK(((long *)mp)[0] == 0 && ((long *)mp)[31] == 0);

    /* Metadata accessor goes through ina_fake_metadata. */
    Fn ma = (Fn)lookup("_$s7SwiftUI14NavigationLinkVMa");
    CHECK(ma != NULL);
    CHECK((void *)ma(0, 0, 0, 0, 0, 0, 0).x0 == fake_meta_storage);

    /* Enum-case tags: nonzero and distinct (active != background). */
    Fn active = (Fn)lookup("_$s7SwiftUI10ScenePhaseO6activeyA2CmFWC");
    Fn bg = (Fn)lookup("_$s7SwiftUI10ScenePhaseO10backgroundyA2CmFWC");
    CHECK(active && bg);
    long active_tag = active(0, 0, 0, 0, 0, 0, 0).x0;
    CHECK(active_tag != 0);
    CHECK(active_tag != bg(0, 0, 0, 0, 0, 0, 0).x0);

    /* EnvironmentValues: scenePhase default is .active in our tag
       encoding; accentColor defaults nil and round-trips a set. */
    Fn phase = (Fn)lookup(
        "_$s7SwiftUI17EnvironmentValuesV10scenePhaseAA05SceneF0Ovg");
    CHECK(phase && phase(0, 0, 0, 0, 0, 0, 0).x0 == active_tag);
    Fn accent_get = (Fn)lookup(
        "_$s7SwiftUI17EnvironmentValuesV11accentColorAA0F0VSgvg");
    Fn accent_set = (Fn)lookup(
        "_$s7SwiftUI17EnvironmentValuesV11accentColorAA0F0VSgvs");
    CHECK(accent_get && accent_set);
    CHECK(accent_get(0, 0, 0, 0, 0, 0, 0).x0 == 0);
    accent_set(4242, 0, 0, 0, 0, 0, 0);
    CHECK(accent_get(0, 0, 0, 0, 0, 0, 0).x0 == 4242);

    /* displayScale default 3.0 (matches uikit.c), settable. */
    Fn scale_get = (Fn)lookup(
        "_$s7SwiftUI17EnvironmentValuesV12displayScale"
        "12CoreGraphics7CGFloatVvg");
    Fn scale_set = (Fn)lookup(
        "_$s7SwiftUI17EnvironmentValuesV12displayScale"
        "12CoreGraphics7CGFloatVvs");
    CHECK(scale_get && scale_set);
    double scale;
    long bits = scale_get(0, 0, 0, 0, 0, 0, 0).x0;
    memcpy(&scale, &bits, 8);
    CHECK(scale == 3.0);
    scale_set(0, 0, 0, 0, 2.0, 0, 0);
    bits = scale_get(0, 0, 0, 0, 0, 0, 0).x0;
    memcpy(&scale, &bits, 8);
    CHECK(scale == 2.0);

    /* PreferenceKey defaults, enum equality, zero statics. */
    Fn readable = (Fn)lookup(
        "_$s7SwiftUI13PreferenceKeyPAAE17_isReadableByHostSbvgZ");
    Fn removed = (Fn)lookup(
        "_$s7SwiftUI13PreferenceKeyPAAE22_includesRemovedValuesSbvgZ");
    CHECK(readable && readable(0, 0, 0, 0, 0, 0, 0).x0 == 1);
    CHECK(removed && removed(0, 0, 0, 0, 0, 0, 0).x0 == 0);
    Fn eq = (Fn)lookup("_$s7SwiftUI10ScenePhaseO2eeoiySbAC_ACtFZ");
    CHECK(eq && eq(active_tag, active_tag, 0, 0, 0, 0, 0).x0 == 1);
    CHECK(eq && eq(active_tag, active_tag + 1, 0, 0, 0, 0, 0).x0 == 0);
    Fn pid = (Fn)lookup(
        "_$s10AppIntents24PersistentlyIdentifiablePAAE"
        "20persistentIdentifierSSvgZ");
    CHECK(pid && pid(0, 0, 0, 0, 0, 0, 0).x0 == 0);

    /* Struct constructor: nonzero tag, first arg preserved in x1. */
    Fn ctor = (Fn)lookup("_$s7SwiftUI15MenuPickerStyleVACycfC");
    CHECK(ctor != NULL);
    struct Pair p = ctor(777, 0, 0, 0, 0, 0, 0);
    CHECK(p.x0 != 0 && p.x1 == 777);

    /* Trace stub returns zero (OpenURLAction handler not run). */
    Fn open_url = (Fn)lookup(
        "_$s7SwiftUI13OpenURLActionV14callAsFunctionyy10Foundation3URLVF");
    CHECK(open_url && open_url(1, 2, 3, 4, 0, 0, 0).x0 == 0);

    if (failures) {
        fprintf(stderr, "swiftui_common_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("swiftui_common_test: PASS (%d symbols)\n",
           ina_swiftui_common_symbol_count);
    return 0;
}
