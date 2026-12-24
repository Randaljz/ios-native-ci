/* Measured tests: frame size, wrap, alignment, spacing/padding, bbox,
 * changed-pixel count, checksum stability, PNG header/dimensions. */
#include "../src/ina_text_layout.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond, ...) do { \
    if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                   printf(__VA_ARGS__); printf("\n"); failures++; } \
    else { printf("ok: "); printf(__VA_ARGS__); printf("\n"); } \
} while (0)
static int near(double a, double b) { return fabs(a - b) < 0.51; }

int main(int argc, char **argv) {
    const char *png_path = argc > 1 ? argv[1] : "build/sample-440x956.png";
    const InaTLColor bg = {248, 248, 250, 255};
    const InaTLColor ink = {20, 20, 28, 255};
    const InaTLColor accent = {0, 110, 220, 255};
    const InaTLColor card = {232, 238, 248, 255};

    /* --- unit: metrics + wrapping --- */
    /* Inter proportional: "Hello" at scale 2 (11.3px) is ~27px,
       not the old monospace stroke width 52.8. */
    CHECK(ina_tl_text_line_width("Hello", 2) > 20 &&
          ina_tl_text_line_width("Hello", 2) < 35 &&
          ina_tl_text_line_width("iiii", 2) < ina_tl_text_line_width("WWWW", 2),
          "Inter proportional Hello@2 = %.0f",
          ina_tl_text_line_width("Hello", 2));
    int lines = ina_tl_text_line_count(
        "The quick brown fox jumps over the lazy dog again", 2, 200, 1);
    CHECK(lines >= 2, "wrap 200px -> %d lines", lines);
    int hard = ina_tl_text_line_count("Supercalifragilisticexpialidocious", 2, 120, 1);
    CHECK(hard >= 2, "hard-break long word 120px -> %d lines", hard);
    int explicit = ina_tl_text_line_count("one\ntwo\nthree", 2, -1, 1);
    CHECK(explicit == 3, "explicit newlines -> %d lines", explicit);

    /* --- sample tree at 440x956 (same frame size as the Feather placeholder) --- */
    InaTLNode title = ina_tl_text("Feather", 6, ink);
    title.bold = 1;
    InaTLNode subtitle = ina_tl_text("Native text and layout renderer", 2, accent);
    subtitle.text_align = INA_TL_CENTER;
    InaTLNode body = ina_tl_text(
        "This paragraph is wrapped by word inside the padded stack. "
        "Alignment, spacing and padding are measured, then the whole "
        "view tree is rasterised into an RGBA framebuffer and written "
        "as a PNG with a checksum for pixel-diff testing.", 3, ink);
    body.line_spacing = 8;

    InaTLNode chip_a = ina_tl_text("440 x 956", 2, ink);
    chip_a.padding = (InaTLInsets){8, 12, 8, 12};
    chip_a.background = card; chip_a.corner_radius = 10;
    InaTLNode chip_b = ina_tl_text("5x7 font", 2, ink);
    chip_b.padding = (InaTLInsets){8, 12, 8, 12};
    chip_b.background = card; chip_b.corner_radius = 10;
    InaTLNode *chip_kids[] = {&chip_a, &chip_b};
    InaTLNode chips = ina_tl_hstack(chip_kids, 2, 12);
    chips.align = INA_TL_CENTER;

    InaTLNode footer = ina_tl_text("Clean-room - no Apple bytes", 2, accent);
    footer.text_align = INA_TL_END;

    InaTLNode *kids[] = {&title, &subtitle, &body, &chips, &footer};
    InaTLNode root = ina_tl_vstack(kids, 5, 20);
    root.padding = (InaTLInsets){48, 28, 40, 28};
    root.align = INA_TL_STRETCH;
    root.background = bg;

    InaTLSize measured = ina_tl_measure(&root, 440, 956);
    printf("measured root: %.0fx%.0f (max 440x956)\n", measured.w, measured.h);
    CHECK(measured.w <= 440 && measured.h <= 956 && measured.h > 300,
          "measured fits frame");

    ina_tl_layout(&root, (InaTLRect){0, 0, 440, 956});
    CHECK(near(title.frame.x, 28) && near(title.frame.y, 48) &&
          near(title.frame.w, 440 - 56),
          "title frame x=%.0f y=%.0f w=%.0f h=%.0f (padding applied)",
          title.frame.x, title.frame.y, title.frame.w, title.frame.h);
    double gap = subtitle.frame.y - (title.frame.y + title.frame.h);
    CHECK(near(gap, 20), "stack spacing title->subtitle = %.0f", gap);
    double chip_gap = chip_b.frame.x - (chip_a.frame.x + chip_a.frame.w);
    CHECK(near(chip_gap, 12), "hstack spacing = %.0f", chip_gap);
    CHECK(chip_a.frame.w > 60 && chip_a.frame.h == 14 + 16,
          "chip padded size %.0fx%.0f", chip_a.frame.w, chip_a.frame.h);
    CHECK(body.frame.h > 4 * 21, "body wrapped height %.0f (>4 lines)", body.frame.h);

    /* --- render + pixel-diff / checksum --- */
    InaTLFramebuffer fb, blank;
    if (!ina_tl_fb_create(&fb, 440, 956, bg) ||
        !ina_tl_fb_create(&blank, 440, 956, bg)) { printf("alloc fail\n"); return 2; }
    ina_tl_render(&root, &fb);
    long changed = ina_tl_fb_diff_count(&blank, &fb);
    long bg_left = ina_tl_fb_count_color(&fb, bg);
    InaTLRect bbox = {0, 0, 0, 0};
    int has_bbox = ina_tl_fb_diff_bbox(&blank, &fb, &bbox);
    uint64_t sum = ina_tl_fb_checksum(&fb);
    printf("frame 440x956 changed=%ld bg_left=%ld bbox=%.0f,%.0f %.0fx%.0f "
           "checksum=%016llx\n", changed, bg_left, bbox.x, bbox.y, bbox.w, bbox.h,
           (unsigned long long)sum);
    CHECK(changed > 12000, "changed pixels %ld > 12000", changed);
    CHECK(changed + bg_left == 440L * 956L, "changed+bg == frame pixels");
    CHECK(has_bbox && bbox.x >= 28 && bbox.y >= 48 &&
          bbox.x + bbox.w <= 440 - 28 + 1 && bbox.y + bbox.h <= 956,
          "ink bbox inside padding horizontally");
    CHECK(ina_tl_fb_diff_count(&fb, &fb) == 0, "self pixel-diff == 0");

    /* determinism: render again into a fresh buffer, same checksum */
    InaTLFramebuffer fb2;
    ina_tl_fb_create(&fb2, 440, 956, bg);
    ina_tl_render(&root, &fb2);
    CHECK(ina_tl_fb_checksum(&fb2) == sum, "checksum deterministic %016llx",
          (unsigned long long)ina_tl_fb_checksum(&fb2));
    ina_tl_fb_free(&fb2);

    /* center alignment: subtitle ink should be roughly centred */
    InaTLFramebuffer only;
    ina_tl_fb_create(&only, 440, 100, bg);
    InaTLNode centered = ina_tl_text("Centered", 3, ink);
    centered.text_align = INA_TL_CENTER;
    ina_tl_layout(&centered, (InaTLRect){0, 0, 440, 100});
    ina_tl_render(&centered, &only);
    InaTLFramebuffer only_blank;
    ina_tl_fb_create(&only_blank, 440, 100, bg);
    InaTLRect cb = {0, 0, 0, 0};
    ina_tl_fb_diff_bbox(&only_blank, &only, &cb);
    double centre = cb.x + cb.w / 2;
    printf("centered ink bbox x=%.0f w=%.0f centre=%.1f (frame centre 220)\n",
           cb.x, cb.w, centre);
    CHECK(fabs(centre - 220) <= 4, "center alignment within 4px");
    ina_tl_fb_free(&only); ina_tl_fb_free(&only_blank);

    /* emoji fallback: Noto Emoji glyph has width + ink */
    CHECK(ina_tl_text_width_px("\xF0\x9F\x98\x80", 34, 0) > 20,
          "emoji width %.0f", ina_tl_text_width_px("\xF0\x9F\x98\x80", 34, 0));
    InaTLFramebuffer emo; ina_tl_fb_create(&emo, 120, 60, bg);
    ina_tl_draw_text_px(&emo, "Hi \xF0\x9F\x98\x80", 10, 10, 34, 1, ink);
    InaTLFramebuffer emo_blank; ina_tl_fb_create(&emo_blank, 120, 60, bg);
    CHECK(ina_tl_fb_diff_count(&emo_blank, &emo) > 300,
          "emoji+Inter ink %ld", ina_tl_fb_diff_count(&emo_blank, &emo));
    ina_tl_fb_free(&emo); ina_tl_fb_free(&emo_blank);

    /* max_lines ellipsis */
    InaTLNode clipped = ina_tl_text("alpha beta gamma delta epsilon zeta", 2, ink);
    clipped.max_lines = 1;
    InaTLSize cs = ina_tl_measure(&clipped, 160, -1);
    CHECK(near(cs.h, 14) && cs.w <= 160, "max_lines=1 size %.0fx%.0f", cs.w, cs.h);

    /* --- PNG --- */
    CHECK(ina_tl_fb_write_png(&fb, png_path), "PNG written to %s", png_path);
    FILE *f = fopen(png_path, "rb");
    unsigned char head[33] = {0};
    size_t got = f ? fread(head, 1, sizeof(head), f) : 0;
    if (f) { fseek(f, 0, SEEK_END); long sz = ftell(f); fclose(f);
             printf("PNG bytes=%ld\n", sz); }
    CHECK(got == sizeof(head) && head[0] == 137 && head[1] == 'P' &&
          memcmp(head + 12, "IHDR", 4) == 0, "PNG signature + IHDR");
    unsigned pw = (head[16] << 24) | (head[17] << 16) | (head[18] << 8) | head[19];
    unsigned ph = (head[20] << 24) | (head[21] << 16) | (head[22] << 8) | head[23];
    CHECK(pw == 440 && ph == 956, "PNG IHDR dims %ux%u", pw, ph);

    ina_tl_fb_free(&fb); ina_tl_fb_free(&blank);
    printf(failures ? "RESULT: %d FAILURES\n" : "RESULT: ALL PASS\n", failures);
    return failures ? 1 : 0;
}
