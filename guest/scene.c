/* Guest: Scene/WindowGroup ABI verification (arm64 Mach-O, own code).
 *
 * Calls the exact SwiftUI symbols a Swift guest imports, using the
 * public Swift arm64 calling convention by hand: closure in x0/x1,
 * generic metadata/witness in x2/x3, indirect result (sret) in x8,
 * self metadata in x20. Proves the runtime registers a WindowGroup
 * descriptor, writes a real scene value into the sret buffer (the
 * old stub left it zeroed), carries it through
 * SceneBuilder.buildBlock, and captured a content closure a consumer
 * can invoke. No Apple code, headers, or binaries. */
#include "ina_scene.h"

extern long write(int fd, const void *buf, unsigned long n);

/* SwiftUI symbols under test, bound by ina-loader. */
extern void ina_wg_content(void)
    __asm__("_$s7SwiftUI11WindowGroupV7contentACyxGxyXE_tcfC");
extern void ina_wg_id_title(void)
    __asm__("_$s7SwiftUI11WindowGroupV2id5title11lazyContentACyxGSSSg_"
            "AA4TextVSgxyctcfC");
extern void ina_scene_build_block(void)
    __asm__("_$s7SwiftUI12SceneBuilderV10buildBlockyxxAA0C0RzlFZ");

static unsigned long slen(const char *s) {
    unsigned long n = 0;
    while (s[n]) n++;
    return n;
}
static void out(const char *s) { write(1, s, slen(s)); }
static int failures;
static void check(int cond, const char *what) {
    out(cond ? "ok   " : "FAIL ");
    out(what);
    out("\n");
    if (!cond) failures++;
}

/* Content closure body, Swift closure ABI: context in x20, indirect
   result buffer in x8. Stores ctx and a marker into the result so
   the test can prove the captured closure is the one invoked. */
__attribute__((naked)) static void test_content(void) {
    __asm__ volatile(
        "str x20, [x8]\n"
        "movz x9, #0xFFEE\n"
        "movk x9, #0xC0, lsl #16\n"
        "str x9, [x8, #8]\n"
        "ret\n");
}

static long ctx_sentinel;
static long metadata_sentinel;
static long witness_sentinel;
static long self_sentinel;

/* Call fn with x0..x7/x8/x20 set exactly as Swift guest code would. */
static void call_swift(void *fn, void *x0, void *x1, void *x2, void *x3,
                       void *x4, void *x5, void *x6, void *x7, void *x8,
                       void *x20) {
    register void *r0 __asm__("x0") = x0;
    register void *r1 __asm__("x1") = x1;
    register void *r2 __asm__("x2") = x2;
    register void *r3 __asm__("x3") = x3;
    register void *r4 __asm__("x4") = x4;
    register void *r5 __asm__("x5") = x5;
    register void *r6 __asm__("x6") = x6;
    register void *r7 __asm__("x7") = x7;
    register void *r8 __asm__("x8") = x8;
    register void *r9 __asm__("x9") = x20;
    register void *r16 __asm__("x16") = fn;
    /* x20 is callee-saved: save/restore it around the Swift call or
       main's live values in x20 are destroyed on return. The target
       is pinned to x16 so mov x20, x9 cannot overwrite it. */
    __asm__ volatile("str x20, [sp, #-16]!\n"
                     "mov x20, x9\n"
                     "blr x16\n"
                     "ldr x20, [sp], #16\n"
                     : "+r"(r0), "+r"(r1), "+r"(r2), "+r"(r3), "+r"(r4),
                       "+r"(r5), "+r"(r6), "+r"(r7), "+r"(r8), "+r"(r9),
                       "+r"(r16)
                     :
                     : "x10", "x11", "x12", "x13", "x14", "x15",
                       "x17", "x21", "x22", "x23", "x24", "x25",
                       "x26", "x27", "x28", "x30", "memory", "cc");
}

int main(void) {
    failures = 0; /* BSS may not be zeroed by loader layout */
    unsigned long long buf[8] = {0};
    unsigned long long buf2[8] = {0};
    unsigned long long result[8] = {0};

    /* WindowGroup(content:) */
    call_swift((void *)ina_wg_content, (void *)test_content, &ctx_sentinel,
               &metadata_sentinel, &witness_sentinel, 0, 0, 0, 0, buf,
               &self_sentinel);
    check(buf[0] != 0, "WindowGroup sret descriptor non-nil");
    check(buf[1] == INA_SCENE_VALUE_MAGIC, "WindowGroup sret magic");
    check(buf[3] == (unsigned long long)(void *)test_content,
          "scene value carries content closure fn");
    check(buf[4] == (unsigned long long)&ctx_sentinel,
          "scene value carries content closure ctx");
    check(ina_scene_count() == 1, "one scene registered");
    check(ina_scene_latest_kind() == INA_SCENE_KIND_WINDOW_GROUP,
          "latest scene kind WindowGroup");
    check(ina_scene_latest_width() == 440.0 &&
              ina_scene_latest_height() == 956.0,
          "default window size 440x956");
    check(ina_scene_latest_content_fn() == (void *)test_content,
          "registry captured content closure");

    /* SceneBuilder.buildBlock(_:) carries the same descriptor. */
    call_swift((void *)ina_scene_build_block, buf, &metadata_sentinel,
               &witness_sentinel, 0, 0, 0, 0, 0, buf2, &self_sentinel);
    check(buf2[0] == buf[0] && buf2[1] == INA_SCENE_VALUE_MAGIC,
          "buildBlock carries descriptor to new sret");
    check(ina_scene_count() == 1, "buildBlock did not duplicate scene");

    /* Consumer invokes the captured content closure. */
    check(ina_scene_invoke_latest_content(result) == 1,
          "content closure invoked");
    check(result[0] == (unsigned long long)&ctx_sentinel &&
              result[1] == 0xC0FFEE,
          "content closure received ctx + sret");

    /* WindowGroup(id:title:lazyContent:) in the register layout
       observed from Feather on arm64 CI: nil id words x0/x1, nil
       title words x2..x5, closure function x6, context x7. */
    unsigned long long buf3[8] = {0};
    call_swift((void *)ina_wg_id_title, 0, 0, 0, 0, 0, 0,
               (void *)test_content, &ctx_sentinel, buf3, &self_sentinel);
    check(buf3[0] != 0 && buf3[1] == INA_SCENE_VALUE_MAGIC,
          "WindowGroup(id:title:) sret descriptor");
    check(ina_scene_count() == 2, "second WindowGroup registered");
    check(ina_scene_latest_content_fn() == (void *)test_content,
          "lazyContent closure captured");

    out(failures ? "SCENE FAIL\n" : "SCENE PASS\n");
    return failures ? 1 : 0;
}
