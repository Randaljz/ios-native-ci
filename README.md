# ios-native-android

Runtime iOS native untuk Android/Linux arm64 **tanpa byte Apple**:
tanpa firmware, tanpa unduhan dari Apple, tanpa SDK Apple. Loader
Mach-O arm64 + stub runtime clean-room hasil rancangan sendiri,
menjalankan kode arm64 langsung di CPU (tanpa emulasi).

Milestone 1 (terbukti di CI arm64): loader memuat Mach-O arm64 hasil
kompilasi sendiri, identitas terbaca `iPhone19,7` (iPhone 18 Pro Max),
program guest jalan native, peak RSS ±1,4 MB.

Gelombang 1 framework (clean-room dari permukaan API publik, katalog
lengkap + prioritas gelombang di `docs/FRAMEWORKS.md`):

- Loader: chained fixups, TLS (`__thread_data` + deskriptor TLV),
  initializer (`__mod_init_func` + `__init_offsets`).
- Runtime Objective-C sendiri: registrasi class dari metadata guest,
  `objc_msgSend`/`objc_msgSendSuper` (trampolin arm64 menjaga semua
  register argumen), alloc/retain/release, selector, introspeksi dasar.
- Foundation inti: NSString/NSMutableString, NSNumber, NSArray/
  NSMutableArray, NSDictionary/NSMutableDictionary, NSData/
  NSMutableData, NSURL, NSError, NSNull, NSJSONSerialization,
  NSUserDefaults (persisten JSON), NSFileManager subset.
- CoreGraphics: geometri CGPoint/CGSize/CGRect.
- Guest ObjC (`guest/objc.m`) menguji semuanya dalam satu program.

Sisa gelombang 1 + awal gelombang 2 (`guest/wave2.m`):

- libdispatch inti: queue serial/concurrent/main/global, async/sync
  dengan blocks, once, semaphore, group, after.
- CoreFoundation inti: CFString, CFNumber, CFArray, CFDictionary,
  CFData, CFBoolean, CFAttributedString.
- Runtime Swift subset: retain/release dan allocObject.
- UIKit inti: UIApplication, UIWindow, UIView, UILabel, UIButton,
  UIControl, UIViewController, UIColor, UIFont, UIScreen;
  `UIApplicationMain` menjalankan delegate, render view tree ke PNG
  (`frame.png`), mensimulasikan tap ke tombol, render ulang
  (`frame-after.png`).
- QuartzCore: CALayer tree + CATransaction. CoreText dasar:
  CTFont/CTLine ukur dan gambar dengan font bitmap sendiri.

Sisa gelombang 2 (`guest/wave2b.m`): NSURLSession HTTPS nyata
(transport libcurl host, TLS verify on), ImageIO PNG/JPEG,
UIImageView, Security/keychain subset lokal, reachability,
Auto Layout dasar, UIScrollView, UINavigationController.

Input/touch (`docs/INPUT-TOUCH.md`): model event down/move/up/cancel
per pointer (multi-touch), hit-testing front-to-back yang menghormati
hidden/alpha/userInteraction/bounds.origin (scroll), state pressed
UIControl (highlighted/tracking/touchInside, drag enter/exit,
up-inside vs up-outside, cancel tanpa aksi), UITouch/UIEvent nyata ke
`touchesBegan/Moved/Ended/Cancelled`, dan antarmuka host untuk Android
dalam poin jendela, koordinat ternormalisasi, atau piksel permukaan.
Bukti: `guest/touch.m` (tap di tombol memicu aksi, tap di luar tidak)
plus test host `tests/touch_*_host_test.c`.

Batas jujur: ini fondasi, bukan iOS lengkap. IPA App Store
terenkripsi tidak akan jalan; kompatibilitas aplikasi hanya seluas
subset API yang ditulis sendiri. Lihat `docs/FRAMEWORKS.md`
dan `docs/ARCHITECTURE.md`.

## Build & test

Butuh `clang` + `lld` (hanya untuk mengompilasi guest contoh) dan
host arm64 untuk eksekusi native; di host lain test berjalan dry-run.

    make test

Lisensi: MIT. Implementasi sendiri; tidak ada kode Apple di repo ini.

## Uji manual link IPA (cryptid + missing)

Tempel link, alat yang unduh dan laporkan missing-nya:

    make ipa-test URL=https://…/App.ipa
    # atau: scripts/ipa-test.py <url-atau-file.ipa> [--run]

Di GitHub: tab **Actions → ipa-test-manual → Run workflow**, isi
`ipa_url`; hasil tampil di ringkasan run + artifact `ipa-test-report`.
Di APK: kolom link + tombol **Uji link IPA (cryptid + missing)**.

Alur: unduh (cap 512 MB, sha256) → ekstrak aman `Payload/*.app` →
cek cryptid (cryptid != 0 = FairPlay, berhenti, tidak dijalankan) →
loader `--dry-run` + tracing `ina-trace/1` → laporan ringkas
(identitas app, framework, import, missing per kategori) di
`ipa-test-out/<bundle-id>/report.json` + `trace.json`.
Exit code CLI: 0 missing 0, 2 ada missing, 3 cryptid != 0, 1 error.
Hanya IPA sah (open-source/resmi unencrypted).
