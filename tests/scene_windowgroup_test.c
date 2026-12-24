/* Host unit test for the Scene/WindowGroup descriptor registry.
 * Links only src/swiftui_scene.c; runs on any host arch:
 *   cc -O2 -Wall -Wextra -o /tmp/scene-test \
 *       tests/scene_windowgroup_test.c src/swiftui_scene.c -pthread
 * The arm64 guest ABI side is covered by guest/scene.c in CI. */
#include "../src/ina_scene.h"
#include <stdio.h>
#include <string.h>

static int failures;
static void check(int cond, const char *what) {
    printf("%s %s\n", cond ? "ok  " : "FAIL", what);
    if (!cond) failures++;
}
static void fake_content(void) {}
static long fake_ctx, fake_metadata, fake_witness, fake_self;

int main(void) {
    check(ina_scene_count() == 0, "registry starts empty");
    check(ina_scene_latest() == NULL, "no latest scene initially");

    InaSceneDescriptor *d = ina_scene_register_window_group(
        (void *)fake_content, &fake_ctx, &fake_metadata, &fake_witness,
        &fake_self, "main", "Feather", INA_SCENE_VIA_HOST_API);
    check(d != NULL, "WindowGroup registered");
    check(ina_scene_count() == 1, "count == 1");
    check(ina_scene_latest() == d, "latest is the WindowGroup");
    check(d->kind == INA_SCENE_KIND_WINDOW_GROUP, "kind WindowGroup");
    check(d->content_fn == (void *)fake_content &&
              d->content_ctx == &fake_ctx,
          "content closure fn+ctx captured");
    check(d->content_metadata == &fake_metadata &&
              d->content_witness == &fake_witness &&
              d->self_metadata == &fake_self,
          "metadata/witness/self captured");
    check(d->has_id && !strcmp(d->id_utf8, "main"), "id captured");
    check(d->has_title && !strcmp(d->title_utf8, "Feather"),
          "title captured");
    check(d->width == 440.0 && d->height == 956.0 && d->size_is_default,
          "default size 440x956");
    check(ina_scene_find_by_id("main") == d, "find by id");
    check(ina_scene_find_by_id("nope") == NULL, "find by id miss");
    check(ina_scene_at(0) == d && ina_scene_at(1) == NULL, "index access");

    /* Scene value round-trip through an sret-like buffer. */
    unsigned long long buf[8] = {0};
    check(ina_scene_write_value(d, buf, sizeof(buf)) ==
              INA_SCENE_VALUE_SIZE,
          "scene value written (64 bytes)");
    check(buf[0] != 0 && buf[1] == INA_SCENE_VALUE_MAGIC,
          "scene value non-nil with magic");
    check(ina_scene_descriptor_from_value(buf) == d,
          "descriptor read back from value");
    unsigned long long zero[8] = {0};
    check(ina_scene_descriptor_from_value(zero) == NULL,
          "zeroed buffer is not a scene (old stub behaviour)");

    /* SceneBuilder.buildBlock carries the descriptor, no duplicate. */
    unsigned long long buf2[8] = {0};
    InaSceneDescriptor *built = ina_scene_build_block_value(
        buf, NULL, buf2, sizeof(buf2), &fake_metadata, &fake_witness);
    check(built == d, "buildBlock carries same descriptor");
    check(d->built_via_builder == 1, "marked built via builder");
    check(ina_scene_count() == 1, "buildBlock did not duplicate");
    check(ina_scene_descriptor_from_value(buf2) == d,
          "buildBlock output value readable");

    /* Unknown scene through buildBlock: generic descriptor, raw kept. */
    uint64_t raw[4] = {0x1111, 0x2222, 0x3333, 0x4444};
    unsigned long long buf3[8] = {0};
    InaSceneDescriptor *generic = ina_scene_build_block_value(
        NULL, raw, buf3, sizeof(buf3), NULL, NULL);
    check(generic && generic->kind == INA_SCENE_KIND_BUILDER_BLOCK,
          "generic scene registered");
    check(generic && generic->raw_input_words[2] == 0x3333,
          "generic raw input preserved");
    check(ina_scene_count() == 2, "count == 2");

    /* Modifier-lane setters. */
    ina_scene_set_default_size(d, 800, 600);
    check(d->width == 800 && d->height == 600 && !d->size_is_default,
          "defaultSize override");
    ina_scene_set_title(d, "Library");
    check(d->has_title && !strcmp(d->title_utf8, "Library"),
          "title override");

    /* Swift small-string decode: "main" + discriminator 0xE4. */
    uint64_t w0 = 0, w1 = 0xE400000000000000ULL;
    memcpy(&w0, "main", 4);
    char decoded[64];
    check(ina_scene_decode_swift_string(w0, w1, decoded, sizeof(decoded)) &&
              !strcmp(decoded, "main"),
          "small string id decodes");
    check(!ina_scene_decode_swift_string(0, 0, decoded, sizeof(decoded)),
          "nil optional does not decode as string");

    /* Content invocation is arm64-only; elsewhere it must refuse
       cleanly rather than call through the wrong ABI. */
#if defined(__aarch64__)
    printf("ok   invoke covered by guest/scene.c on arm64\n");
#else
    unsigned long long result[8] = {0};
    check(ina_scene_invoke_content(d, result) == 0,
          "invoke refuses on non-arm64 host");
#endif

    printf(failures ? "SCENE UNIT FAIL (%d)\n" : "SCENE UNIT PASS\n",
           failures);
    return failures ? 1 : 0;
}
