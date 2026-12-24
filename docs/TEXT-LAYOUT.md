# Text/layout renderer (jalur render native iOS-on-Android)

File: `src/ina_text_layout.h`, `src/ina_text_layout.c` (sudah ter-link ke
`ina-loader` via Makefile), test `tests/test_text_layout.c`.

Renderer teks/layout dasar untuk view tree. Clean-room: nol byte/font/kode
Apple, tidak ada unduhan. Font bitmap 5x7 digambar sendiri di
`src/ina_text_layout.c` (ASCII penuh + aksen Latin-1 dipetakan ke huruf
dasar, codepoint lain jadi `?`).

## API / input node (untuk integrasi)

Satu struct node, children/text dipinjam (caller pemilik):

```c
#include "ina_text_layout.h"

InaTLNode title = ina_tl_text("Feather", 6, (InaTLColor){20,20,28,255});
InaTLNode body  = ina_tl_text("teks panjang ...", 3, ink);
body.line_spacing = 8;                 // wrap default ON
InaTLNode *kids[] = {&title, &body};
InaTLNode root = ina_tl_vstack(kids, 2, 20);   // spacing 20
root.padding = (InaTLInsets){48, 28, 40, 28};
root.align = INA_TL_STRETCH;           // START/CENTER/END/STRETCH (cross)
root.justify = INA_TL_JUSTIFY_START;   // surplus main-axis

InaTLSize s = ina_tl_measure(&root, 440, 956);   // -1 = tak terbatas
ina_tl_layout(&root, (InaTLRect){0, 0, 440, 956}); // isi node.frame
ina_tl_render(&root, &fb);             // RGBA8 row-major, tanpa padding
ina_tl_fb_write_png(&fb, "frame.png");
```

Framebuffer yang sudah ada bisa dibungkus tanpa salin (mis. `InaCGContext`
di repo utama: `pixels/width/height`):

```c
InaTLFramebuffer fb = { ctx->pixels, ctx->width, ctx->height, 0 };
```

Node: `INA_TL_TEXT` (wrap kata + hard-break kata panjang, `\n` eksplisit,
`text_align`, `max_lines` dengan `...`, `bold`), `INA_TL_VSTACK`,
`INA_TL_HSTACK`, `INA_TL_BOX`. Semua node: `padding`, `background`
(alpha 0 = transparan), `corner_radius`, `fixed_w/h` (-1 = otomatis),
`min_w/h`. Render ter-clip ke frame node + framebuffer.

Verifikasi: `ina_tl_fb_checksum` (FNV-1a 64), `ina_tl_fb_diff_count`,
`ina_tl_fb_diff_bbox`, `ina_tl_fb_count_color`.

## Test

```sh
make test-text-layout   # build + jalankan, hasil PNG di build/sample-440x956.png
make test               # ikut menjalankan test di atas + tests/run.sh
```

Bukti terukur (2026-12-24): test 20/20 PASS, frame 440x956, changed
pixels 34.909, checksum FNV-1a `71cc09f1bec46285`, PNG contoh
1.683.709 B sha256
`970f880891acaa80aa278c5a890ae96655d82b86786617bf1b84903f367c91a8`
(PNG tidak di-commit; hasilkan ulang dengan perintah di atas).

## Batas jujur

- Bukan shaping/bidi/kerning; monospace bitmap, skala integer 1..16.
- Tidak ada Scene/WindowGroup, interpretasi SwiftUI, input, atau APK
  (di luar jalur ini).
- Overflow stack tidak dikompresi: anak mempertahankan ukuran terukur,
  render ter-clip. Tidak ada flex-grow/shrink.
- PNG stored-block (tanpa kompresi zlib): file besar, valid.
