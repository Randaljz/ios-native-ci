# Arsitektur: runtime iOS native Android tanpa byte Apple

Jalur bersih: tidak ada firmware Apple, tidak ada unduhan dari Apple, tidak
ada kode/header/SDK Apple. Semua yang jalan adalah implementasi sendiri
(clean-room) dari format dan perilaku yang terdokumentasi publik. Kode
upstream GPL (mis. iDroid) hanya dipelajari idenya; implementasi di repo
ini ditulis sendiri dan berlisensi MIT.

## Komponen

1. **Loader Mach-O arm64** (`src/loader.c`, milestone 1 selesai)
   Parse `mach_header_64`, petakan `LC_SEGMENT_64` dengan slide PIE,
   interpretasi opcode rebase/bind/weak/lazy `LC_DYLD_INFO_ONLY`,
   resolusi simbol impor ke registry runtime sendiri, lompat ke entry
   `LC_MAIN` secara native di CPU arm64. Tanpa emulasi.
2. **dyld pengganti** (sebagian di loader; berikutnya file terpisah)
   Registry simbol per library (`libSystem`, `Foundation`, ...), bind
   eager, laporan simbol belum terimplementasi yang jujur. Berikutnya:
   chained fixups (`LC_DYLD_CHAINED_FIXUPS`) karena binary modern
   memakainya, TLS setup, initializer (`__mod_init_func`), atexit.
3. **Stub libSystem** (`src/runtime.c`, milestone 1: write/read/exit,
   malloc keluarga, mem/str keluarga, puts)
   Berikutnya: pthread subset, dispatch subset, sysctl identitas,
   file I/O di atas sandbox Android, clock, random.
4. **ObjC runtime sendiri** (belum)
   Class registration dari `__objc_classlist`, selector table,
   `objc_msgSend` dengan cache, retain/release (ARC), autorelease pool,
   exceptions subset. Ini gerbang untuk semua kode ObjC/Swift-ObjC.
5. **Foundation subset sendiri** (milestone 1: hanya versi + log)
   Berikutnya bertahap: NSString/NSArray/NSDictionary/NSData/NSNumber,
   NSRunLoop, NSTimer, NSUserDefaults, JSON, URL loading di atas
   jaringan host. Ditulis dari perilaku teramati, bukan menyalin.
6. **CoreGraphics/UIKit subset sendiri** (belum)
   Render ke surface Android (Canvas/SurfaceView lewat JNI), touch ->
   UITouch, UIView/UIViewController/UIApplication lifecycle subset,
   Auto Layout subset. Ini bagian terbesar dan paling tidak lengkap
   untuk waktu lama.
7. **Layanan Mach/XPC pengganti** (belum)
   `bootstrap_look_up` dijawab stub in-process: layanan yang tidak ada
   membalas error bersih, bukan hang. Tidak ada daemon Apple.
8. **Identitas perangkat**
   Model terbaca `iPhone19,7` / "iPhone 18 Pro Max", OS `27.2.1`,
   konsisten di sysctl, UIDevice pengganti, dan environment guest.
   Attestation hardware (App Attest, Secure Enclave, FairPlay) tidak
   bisa dan tidak akan dipalsukan.

## Tingkat kompatibilitas (jujur)

| Tingkat | Isi | Status |
|---|---|---|
| 0 | Program Mach-O arm64 freestanding hasil kompilasi sendiri, impor libSystem dasar | **Terbukti milestone 1** |
| 1 | Program C/C++ iOS sederhana: pthread, file, jaringan POSIX | Berikutnya |
| 2 | Kode ObjC/Foundation non-UI (CLI tool, logika aplikasi) | Butuh ObjC runtime + Foundation subset |
| 3 | Aplikasi UIKit sederhana hasil build sendiri dari source | Butuh UIKit subset besar |
| 4 | IPA pihak ketiga unencrypted dari source terbuka | Bergantung API yang dipakai; per aplikasi |
| — | IPA App Store terenkripsi FairPlay | **Tidak akan pernah jalan di jalur ini** |
| — | Aplikasi yang wajib attestation/DRM Apple | **Tidak jalan** |

Perbedaan mendasar dengan jalur firmware (iDroid): di sana iOS asli
Apple yang jalan sehingga kompatibilitas tinggi tapi wajib unduh ~11 GB
dari Apple. Di sini nol byte Apple dan ukuran kecil, tapi
kompatibilitas hanya seluas subset yang kita tulis sendiri. Aplikasi
nyata memakai ribuan API; mengejarnya adalah pekerjaan bertahun-tahun
sekelas Wine. Milestone 1 membuktikan fondasinya: loader + bind +
eksekusi native bekerja.

## Ukuran

Loader + runtime milestone 1: puluhan KB. Tidak ada unduhan awal sama
sekali; guest adalah file yang dibawa sendiri.

## Anggaran memori keras (HP RAM 4 GB sejak awal)

Desain untuk HP RAM 4 GB bukan optimasi belakangan; anggaran ini
mengikat tiap milestone dan diukur di CI (`peak_rss_kb` dari
`getrusage`, test gagal bila lewat):

| Tingkat | Anggaran RSS runtime + aplikasi |
|---|---|
| Milestone 1 (program sederhana) | **< 512 MB**, ekspektasi < 32 MB |
| Tingkat 1-2 (C/ObjC non-UI) | < 256 MB |
| Tingkat 3 (UIKit sederhana) | < 512 MB |
| Batas keras desain | 1 GB, tidak boleh dilewati |

Cara mencapainya:

- Segment guest dipetakan **file-backed** (`MAP_PRIVATE` dari file
  Mach-O): halaman bersih bisa dibuang kernel saat tekanan memori dan
  dibaca ulang dari file; bind/rebase copy-on-write hanya halaman
  yang disentuh. Tidak ada salinan anonim utuh image.
- Framework yang tidak diimpor aplikasi **tidak dimuat sama sekali**;
  registry simbol malas per library, bukan preload semua stub.
- Stub layanan **satu proses** in-process; tidak ada daemon terpisah,
  tidak ada SpringBoard/backboardd sungguhan yang memakan RAM.
- Cache gambar/font dibatasi kuota dan bisa dibuang (level berikutnya).
- Tidak ada shared cache raksasa: yang resident hanya kode guest +
  subset runtime yang benar-benar disentuh.
