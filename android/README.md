# APK Android (packaging)

APK debug arm64 yang bisa di-sideload lokal, membungkus loader +
runtime clean-room yang sama dengan runner Linux arm64. Nol byte
Apple; guest demo di dalam APK adalah Mach-O buatan sendiri
(`guest/hello.c`, `guest/wave2.m`).

## Cara kerja

- `lib/arm64-v8a/libina_loader.so` adalah executable PIE arm64
  (loader + semua `src/*.c` dari target `ina-loader` di Makefile,
  dikompilasi NDK clang, API 28+). Nama `lib*.so` + `extractNativeLibs`
  membuat Android mengekstraknya ke `nativeLibraryDir`, satu-satunya
  lokasi milik aplikasi yang tetap executable di bawah W^X.
- `MainActivity` hanya glue: menjalankan loader sebagai proses anak
  (crash/hang guest tidak menjatuhkan Activity), menampilkan log,
  dan menampilkan `frame.png`/`frame-after.png` hasil render subset
  UIKit/SwiftUI. Environment guest diarahkan ke `filesDir`
  (`HOME`, `INA_FRAME_PNG`, `INA_TRACE_PATH`, defaults, keychain).
- Uji link IPA: tempel link https IPA unencrypted, tombol
  **Uji link IPA (cryptid + missing)** mengunduh (cap 512 MB),
  mengekstrak, mengecek cryptid (cryptid > 0 = FairPlay, berhenti),
  lalu loader `--dry-run`; ringkasan framework/import/missing per
  kategori tampil di log dari `trace.json`. Setara CLI
  `scripts/ipa-test.py` dan workflow CI `ipa-test-manual`.
- Tombol IPA lokal: memilih file lewat document picker; IPA (zip)
  diekstrak `Payload/<App>.app`-nya (batas 512 MB, guard zip-slip),
  executable diambil dari `CFBundleExecutable`, lalu diserahkan ke
  loader. Mach-O arm64 mentah juga diterima.

## Batas jujur

- Ini packaging, bukan bukti aplikasi pihak ketiga jalan di ponsel.
  IPA hanya berjalan sejauh subset API yang sudah diimplementasikan;
  simbol yang belum ada dilaporkan loader di log (rc 65) apa adanya.
  Feather UI di ponsel **belum** diklaim jalan.
- Belum diuji di ponsel fisik; yang terverifikasi adalah build APK,
  tanda tangan debug, ABI, dan isi native lib (lihat CI
  `android-apk`). Eksekusi native guest terbukti di CI arm64
  (`ci.yml`), bukan dari APK ini.
- Signing masih debug key lokal. `debuggable=true` disengaja untuk
  tahap ini; rilis butuh keystore sendiri + `debuggable=false`.
- Jaringan guest bergantung transport host libcurl (dlopen); Android
  tidak menyediakan libcurl, jadi NSURLSession di ponsel akan gagal
  bersih sampai transport Android ditulis.

## Build

Butuh JDK 17, Android SDK (platform + build-tools), NDK, clang+lld:

    sh android/build-apk.sh

Hasil: `android/build/ina-debug.apk` (tidak di-commit; CI
mengunggahnya sebagai artifact `ina-debug-apk`). Script mencetak
package/version/ABI, ukuran, dan sha256 setelah `apksigner verify`.

Package `dev.ina.iosnative`, versionCode 1, versionName 0.1.0,
minSdk 28, targetSdk 34, ABI tunggal `arm64-v8a` (RAM 4 GB: loader
stripped beberapa MB, satu proses anak, log dibatasi 200 KB).
