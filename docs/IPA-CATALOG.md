# Katalog IPA teruji

Hasil uji `scripts/ipa-test.py` (unduh → ekstrak aman → cek cryptid →
`ina-loader --dry-run` + trace `ina-trace/1`) per 2026-12-24. Angka di
bawah dari `report.json` tiap app; URL adalah URL rilis resmi persis
yang diunduh, kecuali grup lokal (file uji setempat, tanpa URL resmi
tercatat). Katalog ini hanya daftar + urutan tes, bukan klaim app
sudah jalan: dry-run membuktikan loader bisa memetakan executable dan
menghitung simbol missing, bukan eksekusi/UI.

## Aturan: resmi + cryptid 0 saja

- Hanya IPA sah: rilis resmi proyek (GitHub release / situs resmi
  proyek) dan **unencrypted**. IPA bajakan/dekripsi hasil crack tidak
  dipakai, tidak diunduh, tidak dijalankan.
- Gerbang cryptid: executable utama harus `LC_ENCRYPTION_INFO_64
  cryptid = 0` (atau tanpa load command itu, dianggap 0). `cryptid != 0`
  = FairPlay: berhenti, tidak dijalankan, tidak jadi antrean missing
  (CLI exit 3; Worker antrean menolak 422, lihat `docs/IPA-QUEUE.md`).
- Semua entri teruji di bawah arm64 dan cryptid 0. Exit code CLI:
  0 = missing 0, 2 = ada missing, 3 = cryptid != 0, 1 = error
  (termasuk loader gagal format, di bawah).
- Versi/ukuran/sha256 dicatat supaya uji ulang memakai byte yang sama;
  rilis baru = entri baru, bukan menimpa angka lama diam-diam.

## Caveat membaca angka

- **Executable utama saja.** Framework/import/missing hanya dari
  executable utama (`CFBundleExecutable`). Embedded framework, dylib,
  dan appex tidak dihitung — missing mereka belum terlihat sampai
  loader memuatnya. Angka missing karena itu batas bawah kebutuhan API.
- **Cap trace.** Trace loader dibatasi (`src/loader.c`): maks 64
  framework, 8.192 simbol, 8.192 missing, nama 512 char. Nilai bertanda
  `*` menyentuh cap, jadi angka aslinya bisa lebih besar. Provenance
  Alpha simbolnya tepat 8.192*: missing 6.715 itu hitungan dari daftar
  yang terpotong, bukan total sebenarnya.
- **Stub / exe kecil.** Missing 0–4 pada exe mungil bukan kesiapan
  jalan: LiveContainer exe 83.472 B (12 import) dan SparseBox exe
  71.800 B (30 import, kode utama di `SparseBox.debug.dylib`) — kode
  sebenarnya di dylib embedded yang belum dihitung. Bitwarden exe
  1.293.680 B juga parsial (kode besar di BitwardenShared/BitwardenKit
  dkk), missing 327 belum mencakup embedded-nya. AltStore exe
  5.908.640 B + embedded Nuke/Roxas/OpenSSL/AltStoreCore.
- **Anomali simbol 0.** Jellyfin (Expo) 1.1.0: exe 417.169.840 B tapi
  import 0 / missing 0. Itu anomali pembacaan simbol, jangan klaim siap
  jalan; selidiki dulu kenapa loader tidak melihat import-nya.
- **Missing 0 ≠ jalan.** Feather missing 0 berarti semua import exe
  utama ter-resolve di dry-run; eksekusi nyata (entry, UIKit lifecycle,
  render) tetap harus dibuktikan terpisah.

## App teruji (dry-run selesai)

Kolom: IPA/exe dalam byte; FW = framework terdaftar di trace;
Import = simbol import exe utama; sha256 = 16 hex pertama sha256 IPA
(zip resmi untuk Bitwarden: sha256 inner IPA; zip-nya 110.238.242 B,
sha256 `ef524995a75974ea…`).

### Lokal (file uji setempat)

| App | Versi | Bundle | IPA B | Exe B | FW | Import | Missing | Missing per kategori | Sumber resmi | sha256 |
|---|---|---|---:|---:|---:|---:|---:|---|---|---|
| Feather | 2.10.0 | `thewonderofyou.Feather` | 14,207,944 | 21,737,232 | 49 | 4392 | **0** | — | lokal `Feather.ipa` | `5eae7eb0ed3050a3…` |
| Delta | 1.6 | `com.rileytestut.Delta` | 87,734,964 | 19,433,600 | 73 | 3210 | **459** | Swift 283, C++ 105, C/other 50, ObjC class 20, SwiftUI 1 | lokal `Delta_1_6.ipa` | `2e41f24f617b2e73…` |
| UTM | 5.0.9 | `com.utmapp.UTM` | 150,730,029 | 10,174,656 | 102 | 5253 | **1,758** | C/other 1269, Swift 337, SwiftUI 139, ObjC class 13 | lokal `UTM.ipa` | `81a01267b5785e10…` |
| Provenance Alpha | 3.4.0 | `org.provenance-emu.provenance.alpha` | 827,215,558 | 45,029,168 | 64* | 8192* | **6,715** | Swift 4585, SwiftUI 1179, C/other 628, ObjC class 245, C++ 50, ObjC runtime 28 | lokal `Provenance-iOS-NoExtensions.ipa` | `7a5cc018a03182e0…` |

Baris lokal (Feather/Delta/UTM) diukur ulang 2026-12-24 sesudah integrasi
5 branch `catalog/*` (loader-formats, c-objc-common, swift-foundation-common,
swiftui-common, docs) di `catalog/integrate`: Feather 0→0, Delta 944→459,
UTM 2,523→1,758 dari main `7656f9f`. Baris lain masih angka pra-integrasi
(cap trace lama), ukur ulang sebelum dipakai sebagai antrean.

### Utilitas

| App | Versi | Bundle | IPA B | Exe B | FW | Import | Missing | Missing per kategori | Sumber resmi | sha256 |
|---|---|---|---:|---:|---:|---:|---:|---|---|---|
| LiveContainer | 3.8.0 | `com.kdt.livecontainer` | 4,707,271 | 83,472 | 2 | 12 | **0** | — | https://github.com/LiveContainer/LiveContainer/releases/download/3.8.0/LiveContainer.ipa | `b6fea95e30083382…` |
| SparseBox | 2.0 | `com.kdt.SparseBox` | 9,357,334 | 71,800 | 3 | 30 | **4** | C/other 4 | https://github.com/khanhduytran0/SparseBox/releases/download/2.0/SparseBox.ipa | `8c32d8bcb1c9702a…` |
| Bitwarden | 2026.12.0 | `com.8bit.bitwarden` | 69,081,947 | 1,293,680 | 47 | 992 | **327** | Swift 175, C/other 110, ObjC class 22, ObjC runtime 16, C++ 4 | https://github.com/bitwarden/ios/releases/download/v2026.12.0-bwpm/com.8bit.bitwarden-2026.12.0-3722-27.2.ipa.zip (zip resmi; IPA di dalamnya) | `e0398d9464938de1…` |
| StikDebug | 3.4.0 | `com.stik.stikdebug` | 17,399,661 | 49,880,832 | 45 | 3022 | **1,390** | Swift 759, SwiftUI 454, C/other 124, ObjC class 53 | https://github.com/StikDebug/StikDebug/releases/download/3.4.0/StikDebug-3.4.0.ipa | `15267b067ee7c7db…` |
| AltStore | 2.3.1 (tag v2.3) | `com.rileytestut.AltStore` | 40,616,419 | 5,908,640 | 64* | 2986 | **1,588** | Swift 1113, SwiftUI 176, C/other 165, ObjC class 131, ObjC runtime 3 | https://github.com/altstoreio/AltStore/releases/download/v2.3/AltStore_Classic_Notarized_2_3.ipa | `3cffaf3045f34a67…` |
| iTorrent | 2.3.0 (tag v2.3.0-1) | `com.xitrix.iTorrent2` | 25,073,464 | 40,366,816 | 64* | 4086 | **2,226** | C/other 953, Swift 681, SwiftUI 311, C++ 132, ObjC class 127, ObjC runtime 22 | https://github.com/XITRIX/iTorrent/releases/download/v2.3.0-1/iTorrent.ipa | `28bfb87d3b252623…` |

### Emulator

| App | Versi | Bundle | IPA B | Exe B | FW | Import | Missing | Missing per kategori | Sumber resmi | sha256 |
|---|---|---|---:|---:|---:|---:|---:|---|---|---|
| DolphiniOS | 5.0.0b6 | `me.oatmealdome.DolphiniOS-njb-patreon-beta` | 17,963,367 | 2,860,720 | 42 | 1422 | **673** | C++ 331, C/other 196, Swift 73, ObjC class 57, ObjC runtime 16 | https://github.com/OatmealDome/dolphin-ios/releases/download/v5.0.0b6/Non-Jailbroken.ipa | `8460c194f0b24ab3…` |
| PPSSPP | v2.0.2 (plist 20000.2.0) | `org.ppsspp.ppsspp` | 20,556,282 | 20,336,256 | 28 | 1128 | **760** | C++ 541, C/other 185, ObjC class 26, ObjC runtime 8 | https://github.com/hrydgard/ppsspp/releases/download/v2.0.2/PPSSPP-iOS-v2.0.2.ipa | `01e05af4df05fe72…` |
| Delta | 2.0.1 | `com.rileytestut.Delta` | 207,457,043 | 18,166,096 | 64* | 4647 | **1,837** | Swift 1121, SwiftUI 344, C/other 260, ObjC class 92, ObjC runtime 20 | https://cdn.altstore.io/file/altstore/apps/delta/2_0_1.ipa | `7dd1f22e53d02176…` |
| Manic EMU | 2.1.0 | `com.aoshuang.manicemu` | 326,348,407 | 30,494,976 | 64* | 5033 | **2,067** | Swift 875, C/other 794, ObjC class 245, SwiftUI 95, C++ 42, ObjC runtime 16 | https://github.com/Manic-EMU/ManicEMU/releases/download/v2.1.0/ManicEMU.v2.1.0.SideloadJIT.ipa | `e4d0b920ed24da30…` |

### Media / browser

| App | Versi | Bundle | IPA B | Exe B | FW | Import | Missing | Missing per kategori | Sumber resmi | sha256 |
|---|---|---|---:|---:|---:|---:|---:|---|---|---|
| Jellyfin | 1.1.0 | `org.jellyfin.expo` | 195,390,254 | 417,169,840 | 52 | 0 | **0** | — | https://github.com/jellyfin/jellyfin-ios/releases/download/v1.1.0/jellyfin-expo-2154f5f8-ab13-4988-aefe-f775b71f8df5-archive.ipa | `d940af8bac3297c8…` |
| Onion Browser | 3.5.0 | `com.miketigas.OnionBrowser` | 36,397,930 | 35,189,792 | 58 | 2323 | **739** | Swift 344, C/other 316, ObjC class 64, ObjC runtime 15 | https://github.com/OnionBrowser/OnionBrowser/releases/download/v3.5.0/OnionBrowser.ipa | `9aa8e9c8f6239d53…` |
| Swiftfin | v70 (plist 1.0.0) | `org.jellyfin.swiftfin` | 24,133,537 | 13,924,128 | 61 | 3260 | **1,147** | Swift 427, C/other 273, SwiftUI 228, ObjC class 102, C++ 100, ObjC runtime 17 | https://github.com/jellyfin/Swiftfin/releases/download/v70/Swiftfin.iOS.ipa | `d2a1482f333f0683…` |
| Yattee | 2.0.0-beta.278 (plist 2.0.0) | `stream.yattee.app` | 39,795,855 | 54,781,728 | 64* | 4649 | **1,902** | SwiftUI 671, C/other 561, Swift 522, C++ 82, ObjC class 60, ObjC runtime 6 | https://github.com/yattee/yattee/releases/download/2.0.0-beta.278/Yattee-2.0.0-iOS.ipa | `144be06eed90a11b…` |

Catatan grup lokal: Feather 2.10.0 missing **0** (satu-satunya exe
utama penuh yang bersih), Delta 1.6 missing 1.499, UTM 5.0.9 missing
2.946, Provenance Alpha 3.4.0 missing 6.715* (cap simbol). Delta juga
teruji versi 2.0.1 dari CDN AltStore resmi (grup emulator, missing
1.837) — dua versi, dua entri, jangan dicampur.

## Loader gagal format (belum ada angka missing)

IPA resmi cryptid 0, tapi loader berhenti sebelum trace tertulis,
jadi tidak ada `report.json`/missing. Ini antrean perbaikan loader,
bukan antrean API:

| App | Versi | Bundle | IPA B | URL resmi persis | Kegagalan loader |
|---|---|---|---:|---|---|
| VLC | 3.6.4 | `org.videolan.vlc-ios` | 91.516.398 | https://get.videolan.org/vlc-iOS/3.6.4/VLC-iOS.ipa | unsupported rebase type |
| Kodi nightly | 23.0-ALPHA1 | `org.xbmc.kodi-ios` | 273.386.707 | https://mirrors.kodi.tv/nightlies/darwin/ios-arm64/master/kodi-20261223-83d6cc29-master-498-ios64.ipa | unsupported rebase type |
| Brave | 1.21 | `com.brave.ios.browser` | 179.008.306 | https://github.com/brave/brave-ios/releases/download/v1.21/1.21_prod.ipa | unknown rebase opcode |
| Moonlight | 0.9.2 | `com.moonlight-stream.Moonlight` | 2.051.477 | https://github.com/moonlight-stream/moonlight-ios/releases/download/v0.9.2/Moonlight_0_9_2.ipa | crash signal 11, fase load |
| Spotube | v6.2.0 (plist 1.0) | `org.spotube.spotube.Spotube` | 47.659.467 | https://github.com/team-spotube/spotube/releases/download/v6.2.0/Spotube-ios.ipa | unsupported chained imports format |
| Streamyfin | 0.55.2 | `com.fredrikburmester.streamyfin` | 73.761.532 | https://github.com/streamyfin/streamyfin/releases/download/v0.55.2/streamyfin-ios.ipa | unsupported chained imports format |

Versi di atas asset IPA resmi terakhir yang tersedia untuk proyek itu
(Brave/Moonlight rilis terbarunya tanpa IPA; Kodi stable resmi hanya
`.deb`, IPA hanya nightly mirrors.kodi.tv; VLC 3.6.4 binary resmi
terakhir di get.videolan.org). Uji ulang sesudah format loader-nya
didukung, lalu pindahkan ke tabel teruji dengan angka hasil ukur.

## Seed tanpa IPA resmi

Dicek di rilis resmi proyek (GitHub API, 2026-12-24): tidak ada asset
`.ipa` resmi, jadi tidak diuji dan tidak dicarikan dari sumber lain.
Jangan ambil IPA app ini dari situs pihak ketiga.

- Utilitas: Nextcloud iOS (nextcloud/ios 35.3.1, 0 asset), WireGuard
  (WireGuard/wireguard-apple, 0 release), a-Shell (holzschu/a-shell,
  hanya tarball Python 2022; App Store), LibTerm (ColdGrub1384/LibTerm,
  0 release), Blink Shell (blinksh/blink, 0 release), Nugget
  (leminlimez/Nugget v7.4.1, hanya Linux/macOS/Windows — bukan app iOS).
- Media/browser/komunikasi: Firefox iOS (307 rilis, 0 IPA), DuckDuckGo
  iOS (211 rilis, 0), Element X iOS (201 rilis, 0), Element iOS (100
  rilis terakhir, 0 — hanya dSYM zip), IceCubes (134 rilis, 0),
  Mastodon iOS (45 rilis, 0). Swiftfin terbaru 1.7.2 juga tanpa IPA
  (yang teruji v70, asset IPA resmi terakhir).

## Urutan tes berikutnya

Prinsip: yang paling dekat jalan dulu, stub/anomali tidak menipu
antrean, perbaikan format loader jalan paralel karena membuka 6 app
sekaligus.

1. **Feather 2.10.0** (missing 0) — bukti eksekusi nyata berikutnya:
   entry + lifecycle + render, bukan dry-run lagi.
2. **SparseBox 2.0** (4) dan **LiveContainer 3.8.0** (0) — bukan karena
   hampir jalan, tapi untuk memaksa loader memuat `.debug.dylib` /
   embedded-nya; angka sebenarnya baru muncul sesudah itu.
3. **Bitwarden 2026.12.0** (327, parsial) — kecil, tapi hitung juga
   embedded BitwardenShared/BitwardenKit sebelum menyimpulkan.
4. Missing menengah exe penuh, urut naik: **DolphiniOS 673** (C++
   dominan), **Onion Browser 739**, **PPSSPP 760** (C++ dominan),
   **Swiftfin 1.147**, **StikDebug 1.390**, **Delta 1.6 1.499** lalu
   **Delta 2.0.1 1.837** (versi baru sesudah versi lokal bersih),
   **AltStore 1.588** di antara keduanya bila antrean Swift yang
   dikerjakan.
5. Missing besar: **Yattee 1.902**, **Manic EMU 2.067**, **iTorrent
   2.226**, **UTM 2.946** — sesudah permukaan Swift/SwiftUI/C++ dari
   langkah 4 terbukti, karena kategori dominannya sama.
6. **Provenance Alpha 6.715*** terakhir: naikkan/ukur ulang cap trace
   8.192 dulu supaya targetnya angka nyata, bukan potongan.
7. Paralel, jalur loader: chained imports format (Spotube, Streamyfin),
   rebase type/opcode (VLC, Kodi, Brave), crash load Moonlight —
   sesudah tiap format beres, uji ulang app-nya dan masukkan ke tabel.
8. **Jellyfin (Expo)** di luar antrean sampai anomali import 0
   dijelaskan; seed tanpa IPA resmi tidak dites sampai proyeknya
   menerbitkan IPA resmi cryptid 0.
