# Katalog framework iOS clean-room

Katalog ini adalah peta kerja runtime iOS native Android rancangan
sendiri: **nol byte, nol kode, nol header, dan nol SDK Apple**.
Loader Mach-O arm64 sudah terbukti berjalan native dengan RSS sekitar
**1,4 MB** pada program uji milestone 1. Target perangkat adalah HP
RAM **4 GB**; identitas yang dilaporkan runtime adalah `iPhone19,7`
(iPhone 18 Pro Max). Lihat `docs/ARCHITECTURE.md` untuk arsitektur dan
anggaran memori yang mengikat katalog ini.

"Semua framework di-RE lalu dimasukkan ke native" di sini berarti
semua framework publik yang relevan **dikatalogkan dari permukaan API
publiknya** — nama simbol/kelas/metode publik, perilaku yang
terdokumentasi, dan perilaku teramati dari program uji buatan sendiri —
lalu diimplementasikan ulang dari nol di atas layanan host Android.
Bukan berarti membongkar, menyalin, atau meniru implementasi internal
Apple. Cara lain akan melanggar aturan nol-byte-Apple repo ini dan
tidak menghasilkan kode yang boleh didistribusikan.

## Prinsip clean-room dan prioritas

1. **Sumber yang boleh dipakai:** dokumentasi API publik, spesifikasi
   format publik (Mach-O, dyld chained fixups), daftar impor dari
   binary buatan sendiri, dan uji black-box atas program buatan
   sendiri. Header/SDK Apple tidak disalin; deklarasi ditulis sendiri
   seperlunya untuk ABI.
2. **Yang tidak dikerjakan:** API privat, kelas/metode tak
   terdokumentasi, pembongkaran binary Apple, dan pemalsuan
   attestation/DRM (lihat "Batas jujur").
3. **Urutan gelombang** ditentukan oleh, berurutan: (a) menjadi
   prasyarat framework lain, (b) frekuensi pakai aplikasi nyata,
   (c) memblokir atau tidaknya aplikasi sederhana, (d) biaya RAM/CPU
   di HP 4 GB, (e) ada/tidaknya padanan host Android yang masuk akal.
4. **Muat malas (lazy):** framework yang tidak diimpor aplikasi tidak
   dimuat sama sekali. Stub layanan berjalan in-process; tidak ada
   daemon per framework. Cache gambar/font/shader wajib berkuota dan
   bisa dibuang di bawah tekanan memori.
5. **Gagal secara jujur:** simbol/kelas yang belum ada dilaporkan
   sebagai belum terimplementasi atau mengembalikan error bersih,
   bukan hang, bukan hasil palsu yang terlihat berhasil.
6. **Frekuensi pakai** di tabel bersifat kualitatif
   (Universal / Sangat tinggi / Tinggi / Sedang / Rendah / Niche),
   dinilai dari peran framework dalam aplikasi iOS nyata dan apakah
   ia terhubung langsung atau hanya transitif lewat framework lain.
   Ini bukan angka telemetri; jangan dibaca sebagai persentase.

## Status saat ini

| Bagian | Status |
|---|---|
| Loader Mach-O arm64 (segment, rebase/bind, entry `LC_MAIN`, eksekusi native) | **Terbukti**, RSS ±1,4 MB pada program uji |
| libSystem dasar (write/read/exit, malloc, mem/str, puts) | Ada, subset kecil |
| Foundation inti (NSString/NSNumber/NSArray/NSDictionary/NSData/NSURL/JSON/UserDefaults/FileManager) | **Gelombang 1, terbukti CI arm64** |
| Chained fixups (`LC_DYLD_CHAINED_FIXUPS`), TLS, initializer (`__mod_init_func`) | **Gelombang 1, terbukti CI arm64** |
| ObjC runtime sendiri | **Gelombang 1, terbukti CI arm64** |
| CoreGraphics geometri (titik/ukuran/rect/transform) | **Gelombang 1, terbukti CI arm64** |
| libdispatch inti (queue serial/concurrent/main, async/sync, once, semaphore, group, after, blocks) | **Gelombang 1 selesai, guest wave2** |
| CoreFoundation inti (CFString/CFNumber/CFArray/CFDictionary/CFData/CFBoolean/CFAttributedString) | **Gelombang 1 selesai, guest wave2** |
| Runtime Swift subset (retain/release, allocObject/deallocObject, once) | **Subset realistis; metadata/stdlib Swift belum** |
| UIKit inti (UIApplication/UIWindow/UIView/UILabel/UIButton/UIControl/UIViewController/UIColor/UIFont/UIScreen) | **Gelombang 2 mulai: guest tampil, render PNG, tap simulasi** |
| QuartzCore (CALayer tree, CATransaction) | **Gelombang 2 dasar; animasi timing belum** |
| CoreText dasar (CTFont/CTLine ukur+gambar, font bitmap sendiri) | **Gelombang 2 dasar; shaping/bidi/font asli belum** |
| CGColor/CGContext bitmap dasar | **Gelombang 2 dasar** |
| CFNetwork/URLSession HTTPS subset (NSURLSession/Request/Response, completion handler, transport libcurl host dlopen, TLS verify on) | **Gelombang 2, guest wave2b** |
| ImageIO (PNG decode/encode nyata, JPEG decode via libjpeg host, UIImage/UIImageView) | **Gelombang 2, guest wave2b** |
| Security/keychain subset lokal (SecItem generic password, store file 0600, bukan enkripsi/enclave) | **Gelombang 2, guest wave2b** |
| SystemConfiguration reachability (DNS resolve nyata, callback NO jujur) | **Gelombang 2, guest wave2b** |
| Auto Layout dasar + UIScrollView + UINavigationController subset | **Gelombang 2, guest wave2b** |
| Framework lain di katalog | Belum; audio/UTI/OSLog gelombang 2 belum |

Gelombang 1 selesai pada subset inti di atas. Gelombang 2: aplikasi
UIKit tampil dan menerima tap, HTTPS fetch nyata, gambar PNG/JPEG
tampil via UIImageView, keychain roundtrip, Auto Layout/scroll/
navigation subset (guest wave2 + wave2b). Audio, UTI, dan OSLog
gelombang 2 belum dikerjakan. Katalog di bawah adalah rencana,
bukan klaim kompatibilitas.

## Gelombang implementasi

| Gelombang | Isi | Kriteria selesai (ringkas) |
|---|---|---|
| **1 — Fondasi eksekusi** | dyld pengganti lengkap (chained fixups, TLS, initializer, atexit), libSystem inti, libobjc, libdispatch inti, CoreFoundation inti, Foundation inti, CoreGraphics geometri, runtime Swift inti (subset) | Program C/ObjC/Swift non-UI buatan sendiri jalan: koleksi, string, file, thread, JSON, timer; RSS tetap jauh di bawah anggaran |
| **2 — UI dan layanan dasar** | UIKit inti, QuartzCore/CoreAnimation, CoreText, ImageIO, CFNetwork + Network, Security subset, SystemConfiguration, UniformTypeIdentifiers, os/OSLog, AudioToolbox/CoreAudio dasar | Aplikasi UIKit sederhana buatan sendiri tampil, menerima sentuhan, jaringan HTTPS, simpan preferensi/keychain; preview = hasil render |
| **3 — Aplikasi nyata umum** | AVFoundation/AVKit, Photos/PhotosUI, CoreLocation, MapKit, CoreData, WebKit (di atas WebView host), Metal dasar, MediaPlayer, UserNotifications, BackgroundTasks, Contacts, EventKit, LocalAuthentication, PDFKit, SafariServices, MessageUI | Aplikasi contoh per domain (kamera, peta, media, dokumen, web) jalan ujung-ke-ujung di HP RAM 4 GB |
| **4 — Modern dan kaya fitur** | SwiftUI, Combine, SwiftData, WidgetKit/ActivityKit/AppIntents, Charts, CoreML, Vision, NaturalLanguage, Speech, ARKit/RealityKit, SceneKit/SpriteKit, CoreBluetooth, CoreNFC, HealthKit, HomeKit, GameKit/GameController, PencilKit, CloudKit (subset lokal), StoreKit (subset non-transaksi) | Aplikasi SwiftUI/Combine sederhana dan contoh ML/AR dasar jalan; yang bergantung server Apple tetap error jujur |
| **5 — Niche, stub, dan penolakan jujur** | CarPlay, CallKit/PushKit, WatchConnectivity, Intents/SiriKit, CoreTelephony, NetworkExtension, ExternalAccessory, MultipeerConnectivity, ReplayKit, PassKit, MetricKit, AdSupport/AppTrackingTransparency, DeviceCheck/App Attest, FairPlay | Setiap nama publik terdaftar: terimplementasi subset, stub error bersih, atau dinyatakan tidak bisa — tidak ada yang diam-diam hang |

Framework yang tidak masuk gelombang mana pun secara eksplisit tetap
diperlakukan menurut aturan gelombang 5: terdaftar, lalu stub jujur
sampai ada alasan frekuensi untuk menaikkannya.

## Katalog

Kolom "Permukaan API inti" hanya menyebut bagian yang menentukan
beban implementasi, bukan daftar lengkap simbol. "Gel." = gelombang.

### Fondasi sistem dan bahasa

| Framework | Peran | Permukaan API inti | Frekuensi | Gel. |
|---|---|---|---|---|
| libSystem (libc, libm, libpthread, libdl, libSystem.B) | ABI dasar semua binary: memori, string, file POSIX, thread, sinyal, waktu, acak, sysctl identitas | `malloc` keluarga, `mem*`/`str*`, `open/read/write`, `pthread_*`, `clock_gettime`, `arc4random`, `sysctlbyname`, `dlopen/dlsym` | Universal — semua binary mengimpornya | 1 |
| dyld (pengganti, bukan framework aplikasi) | Memuat image, fixup, TLS, initializer, registry simbol per library | `LC_DYLD_CHAINED_FIXUPS`, rebase/bind/lazy, `__mod_init_func`, `atexit`, laporan simbol hilang | Universal — prasyarat eksekusi | 1 |
| libobjc (ObjC runtime) | Kelas, selector, dispatch pesan, ARC, pool, exception | `objc_msgSend` + cache, registrasi `__objc_classlist`, retain/release, autorelease pool, kategori, protokol | Universal untuk ObjC/Swift-ObjC; gerbang Foundation/UIKit | 1 |
| libdispatch (GCD) | Antrean kerja dan sinkronisasi | `dispatch_async/sync`, serial/concurrent queue, semaphore, group, timer source, main queue | Sangat tinggi — dipakai Foundation/UIKit dan aplikasi langsung | 1 |
| libxpc / layanan Mach (pengganti in-process) | IPC ke layanan sistem | `bootstrap_look_up`, koneksi XPC dasar; layanan tak ada = error bersih | Tinggi secara transitif; jarang dipakai langsung | 1–2 |
| Runtime Swift (libswiftCore, libswift_Concurrency, libswiftDispatch, libswiftObjectiveC) | Tipe nilai, ARC Swift, async/await, interop ObjC | Metadata tipe, witness table, executor concurrency, bridging NSString/NSArray | Sangat tinggi pada aplikasi Swift modern; subset saja yang realistis | 1 (inti), 4 (concurrency penuh) |
| CoreFoundation | Tipe C dasar di bawah Foundation: string, koleksi, run loop, URL, preferensi | `CFString/CFArray/CFDictionary/CFData`, `CFRunLoop`, `CFURL`, `CFPreferences`, `CFDate` | Universal secara transitif; langsung pada kode C lama | 1 |
| Foundation | Lapisan ObjC/Swift dasar: koleksi, string, data, file, jaringan tingkat tinggi, JSON, tanggal, notifikasi | `NSString/NSArray/NSDictionary/NSData/NSNumber`, `NSRunLoop/NSTimer`, `NSUserDefaults`, `NSJSONSerialization`, `NSURLSession`, `FileManager`, `NotificationCenter`, `Codable` pendukung | Universal — hampir semua aplikasi | 1 (inti), 2 (URLSession penuh) |
| os / OSLog | Logging dan signpost | `os_log`, `Logger`, signpost interval | Tinggi, tapi murah: petakan ke log host | 2 |
| SystemConfiguration | Keadaan jaringan dan preferensi sistem | `SCNetworkReachability`, proxy settings | Sedang; sering transitif lewat CFNetwork | 2 |
| UniformTypeIdentifiers | Tipe berkas/UTI | `UTType`, konformansi tipe | Sedang, naik di aplikasi dokumen/berbagi | 2 |
| Accelerate + simd | Matematika vektor/matriks, DSP, BLAS | `vDSP`, `vImage`, tipe `simd_float4` dsb. | Sedang; transitif di media/ML, langsung di audio/grafis | 3 |
| IOKit (subset publik) | Akses perangkat tingkat rendah | Registry entri dasar; sebagian besar permukaan iOS bersifat privat | Rendah dan sebagian privat — subset publik saja | 5 |
| Sandbox / libSystem privasi (pengganti) | Isolasi file aplikasi | Kontainer per aplikasi di penyimpanan host, izin runtime Android | Universal secara perilaku, bukan API langsung | 1–2 |

### UI, grafis, dan teks

| Framework | Peran | Permukaan API inti | Frekuensi | Gel. |
|---|---|---|---|---|
| CoreGraphics (Quartz 2D) | Geometri, path, warna, gambar bitmap, PDF, konteks gambar | `CGPoint/CGSize/CGRect/CGAffineTransform`, `CGPath`, `CGContext`, `CGImage`, `CGColorSpace` | Universal transitif lewat UIKit; geometri dipakai di mana-mana | 1 (geometri), 2 (render) |
| QuartzCore (CoreAnimation) | Layer, animasi, compositing | `CALayer`, `CAAnimation`, `CATransaction`, `CADisplayLink`, `CAMetalLayer` | Universal transitif lewat UIKit | 2 |
| UIKit | Antarmuka aplikasi: window, view, kontrol, navigasi, sentuhan, lifecycle | `UIApplication/UIApplicationDelegate`, `UIView/UIViewController`, `UILabel/UIButton/UITableView/UICollectionView`, Auto Layout, gesture, `UITouch`, trait collection, dark mode | Universal untuk aplikasi GUI non-SwiftUI; tetap fondasi SwiftUI | 2 |
| CoreText | Layout dan shaping teks, font | `CTFont`, `CTLine/CTFrame`, atribut string | Sangat tinggi transitif (semua teks); metrik font host akan berbeda | 2 |
| ImageIO | Baca/tulis format gambar | `CGImageSource/CGImageDestination`, metadata EXIF | Tinggi — foto, thumbnail, unggahan | 2 |
| CoreImage | Filter gambar GPU/CPU | `CIFilter`, `CIContext`, `CIImage` | Sedang — editor foto/kamera | 3 |
| Metal | GPU: command buffer, shader, tekstur | `MTLDevice`, `MTLCommandQueue`, pipeline state, `MTLBuffer/Texture`; shader MSL perlu penerjemahan | Tinggi transitif (render modern), langsung di game/ML; beban besar | 3 (dasar), 4 (lanjut) |
| MetalKit / MetalPerformanceShaders | Pembantu Metal dan kernel siap pakai | `MTKView`, loader tekstur, kernel MPS | Sedang, mengikuti Metal | 4 |
| SwiftUI | UI deklaratif modern | `View`, state/binding, layout, navigasi, daftar, animasi; diffing view tree | Tinggi dan naik, tapi permukaan raksasa dan berubah tiap rilis | 4 |
| Combine | Stream reaktif | `Publisher/Subscriber`, operator, `PassthroughSubject`, scheduler | Sedang–tinggi di aplikasi Swift | 4 |
| Charts | Grafik deklaratif | `Chart`, mark, skala, sumbu | Rendah–sedang | 4 |
| SceneKit / SpriteKit | Grafis 3D/2D game tingkat tinggi | Scene graph, node, fisika dasar, sprite, aksi | Rendah–sedang (game kasual) | 4 |
| PencilKit | Coretan dan kanvas pensil | `PKCanvasView`, `PKDrawing` | Rendah (iPad-sentris) | 4 |
| PDFKit | Tampil/anotasi PDF | `PDFView`, `PDFDocument`, anotasi | Sedang di aplikasi dokumen | 3 |
| QuickLook | Pratinjau berkas | `QLPreviewController` | Sedang | 3 |
| WebKit | Mesin web dalam aplikasi | `WKWebView`, navigasi, JavaScript bridge, cookie store | Tinggi, tapi mesin penuh tidak realistis: petakan ke WebView host, semantik berbeda | 3 |
| SafariServices | Browser dalam aplikasi, login web | `SFSafariViewController`, `ASWebAuthenticationSession` | Sedang–tinggi untuk login/tautan | 3 |
| AuthenticationServices | Sign in with Apple, passkey, autofill kata sandi | `ASAuthorizationController`, credential provider | Sedang; bagian server Apple tidak bisa (lihat batas) | 4–5 |

### Jaringan, keamanan, dan data

| Framework | Peran | Permukaan API inti | Frekuensi | Gel. |
|---|---|---|---|---|
| CFNetwork | HTTP/HTTPS tingkat C, cookie, proxy, cache | `CFURLRequest`, `CFReadStream` HTTP, cookie storage | Tinggi transitif di bawah URLSession | 2 |
| Network | Koneksi modern TCP/UDP/QUIC, listener, path monitor | `NWConnection`, `NWListener`, `NWPathMonitor`, parameter TLS | Sedang–tinggi, naik menggantikan socket mentah | 2 |
| Security | Keychain, sertifikat, TLS, kripto tingkat rendah | `SecItem*` (keychain), `SecTrust`, `SecKey`, `SecRandom` | Sangat tinggi — token/login; petakan ke Android Keystore + penyimpanan terenkripsi | 2 (subset), 5 (enclave) |
| CryptoKit | Kripto modern Swift | Hash, HMAC, AES-GCM, ChaChaPoly, kurva eliptik, HKDF | Sedang–tinggi di aplikasi Swift | 3 |
| LocalAuthentication | Biometrik dan passcode | `LAContext.evaluatePolicy` | Tinggi di aplikasi keuangan/login; petakan ke biometrik host | 3 |
| CoreData | Persistensi objek di atas SQLite | `NSManagedObjectContext`, fetch request, migrasi model | Tinggi di aplikasi lama/menengah | 3 |
| SwiftData | Persistensi deklaratif penerus CoreData | `@Model`, `ModelContainer`, query | Rendah–sedang, naik | 4 |
| CloudKit | Sinkronisasi iCloud | Record, zone, subscription, share | Rendah–sedang; server Apple tidak bisa digantikan | 4 (lokal), 5 (server) |
| BackgroundTasks | Kerja latar terjadwal | `BGTaskScheduler`, refresh/processing task | Sedang; dibatasi kebijakan latar host | 3 |
| UserNotifications | Notifikasi lokal dan jarak jauh | `UNUserNotificationCenter`, request, trigger, kategori | Tinggi; lokal bisa, push APNs tidak | 3 (lokal), 5 (APNs) |
| PushKit | Push VoIP | `PKPushRegistry` | Rendah (aplikasi telepon) | 5 |
| NetworkExtension | VPN, filter konten, hotspot | `NETunnelProvider`, content filter | Rendah dan sangat terikat sistem | 5 |
| MultipeerConnectivity | Koneksi antarperangkat dekat | Session, browser/advertiser | Rendah | 5 |

### Media, kamera, dan lokasi

| Framework | Peran | Permukaan API inti | Frekuensi | Gel. |
|---|---|---|---|---|
| CoreMedia / CoreVideo | Sample buffer, waktu media, pixel buffer | `CMSampleBuffer`, `CMTime`, `CVPixelBuffer` | Tinggi transitif di media/kamera | 3 |
| AVFoundation | Audio/video: putar, rekam, kamera, edit | `AVPlayer`, `AVCaptureSession`, `AVAsset`, `AVAudioSession`, `AVAudioEngine` | Sangat tinggi — media/kamera/komunikasi; petakan ke MediaCodec/Camera2/AudioTrack host | 3 |
| AVKit | UI pemutar video siap pakai | `AVPlayerViewController` | Sedang | 3 |
| AudioToolbox / CoreAudio | Audio tingkat rendah, codec, unit audio | Audio queue, audio unit, `AudioServicesPlaySystemSound` | Sedang; transitif di musik/game | 3 |
| MediaPlayer | Perpustakaan musik, info now-playing, remote command | `MPNowPlayingInfoCenter`, `MPRemoteCommandCenter` | Sedang | 3 |
| VideoToolbox | Codec video perangkat keras | `VTCompressionSession/VTDecompressionSession` | Sedang transitif; petakan ke MediaCodec | 3 |
| Photos / PhotosUI | Perpustakaan foto dan pemilih foto | `PHAsset`, `PHPhotoLibrary`, `PHPickerViewController` | Sangat tinggi — unggah/pilih foto; petakan ke Photo Picker/MediaStore host | 3 |
| CoreLocation | GPS, geofence, heading, geocode | `CLLocationManager`, region monitoring, `CLGeocoder` | Sangat tinggi; petakan ke LocationManager host, akurasi/izin mengikuti host | 3 |
| MapKit | Peta, anotasi, rute, pencarian tempat | `MKMapView`, annotation, overlay, directions | Tinggi di aplikasi lokasi; ubin peta harus dari penyedia host/terbuka, bukan Apple Maps | 3 |
| CoreMotion | Akselerometer, giroskop, pedometer, aktivitas | `CMMotionManager`, `CMPedometer` | Sedang (fitness/game) | 4 |
| CoreHaptics | Pola getaran | `CHHapticEngine`, pola transient/continuous | Rendah–sedang | 4 |
| ReplayKit | Rekam/siar layar | `RPScreenRecorder`, broadcast extension | Rendah | 5 |
| VisionKit | Pindai dokumen/teks dari kamera | Document camera, data scanner | Rendah–sedang | 4 |

### ML, AR, dan kecerdasan

| Framework | Peran | Permukaan API inti | Frekuensi | Gel. |
|---|---|---|---|---|
| CoreML | Inferensi model ML di perangkat | `MLModel`, prediksi, compute units; format model `.mlmodel` | Sedang; runtime sendiri subset, akselerasi mengikuti host | 4 |
| Vision | Deteksi wajah/teks/objek, OCR | `VNRequest` keluarga, `VNImageRequestHandler` | Sedang | 4 |
| NaturalLanguage | Tokenisasi, bahasa, embedding, sentimen | `NLTokenizer`, `NLLanguageRecognizer`, embedding | Rendah–sedang | 4 |
| Speech | Pengenalan ucapan | `SFSpeechRecognizer`, request audio buffer | Rendah–sedang; model host berbeda | 4 |
| ARKit | Augmented reality: tracking dunia, anchor, wajah | `ARSession`, konfigurasi tracking, anchor, raycast | Rendah (niche); petakan sebagian ke ARCore host bila ada | 4 |
| RealityKit | Render dan ECS untuk AR | Entity, component, material, animasi | Rendah, mengikuti ARKit | 4 |
| SoundAnalysis / ShazamKit | Klasifikasi suara, sidik audio | Analyzer, signature generator | Niche | 5 |
| Translation | Terjemahan di perangkat | `TranslationSession` | Rendah | 5 |

### Perangkat, layanan, dan integrasi sistem

| Framework | Peran | Permukaan API inti | Frekuensi | Gel. |
|---|---|---|---|---|
| Contacts / ContactsUI | Buku alamat dan pemilih kontak | `CNContactStore`, fetch, picker | Sedang; izin host | 3 |
| EventKit / EventKitUI | Kalender dan pengingat | `EKEventStore`, event, reminder | Sedang | 3 |
| MessageUI | Komposer email/SMS dalam aplikasi | `MFMailComposeViewController`, `MFMessageComposeViewController` | Sedang; serahkan ke aplikasi host | 3 |
| CoreBluetooth | Bluetooth LE | `CBCentralManager`, peripheral, karakteristik | Sedang (perangkat pendamping) | 4 |
| CoreNFC | Baca/tulis tag NFC | `NFCNDEFReaderSession`, tag session | Rendah–sedang | 4 |
| HealthKit | Data kesehatan dan kebugaran | `HKHealthStore`, query sampel, workout | Rendah–sedang; data host tidak setara | 4 |
| HomeKit | Rumah pintar | `HMHomeManager`, aksesori, karakteristik | Rendah | 4 |
| GameKit / GameController | Game Center, papan skor, kontroler | `GKLocalPlayer`, leaderboard, `GCController` | Rendah; layanan Game Center tidak bisa | 4–5 |
| StoreKit | Pembelian dalam aplikasi dan langganan | `Product`, `Transaction`, `AppStore` | Tinggi di aplikasi berbayar; transaksi nyata Apple tidak bisa | 4 (subset), 5 (transaksi) |
| PassKit | Wallet, Apple Pay, pass | `PKPaymentAuthorizationController`, pass library | Sedang; Apple Pay tidak bisa | 5 |
| WidgetKit / ActivityKit / AppIntents | Widget, Live Activity, pintasan/intent sistem | Timeline provider, activity attributes, `AppIntent` | Sedang di aplikasi modern; permukaan host berbeda | 4 |
| CoreSpotlight | Indeks pencarian sistem | `CSSearchableIndex`, item terindeks | Rendah–sedang | 4 |
| Intents / SiriKit | Intent Siri dan pintasan lama | `INIntent` keluarga, handler | Rendah | 5 |
| CallKit | UI panggilan VoIP sistem | `CXProvider`, `CXCallController` | Rendah | 5 |
| CarPlay | Antarmuka mobil | Template CarPlay | Niche | 5 |
| WatchConnectivity | Komunikasi iPhone–Apple Watch | `WCSession` | Rendah; tidak ada padanan host | 5 |
| CoreTelephony | Info operator dan panggilan | `CTTelephonyNetworkInfo`, call center | Rendah; data host terbatas/berizin | 5 |
| ExternalAccessory | Aksesori MFi | `EAAccessoryManager`, session | Niche | 5 |
| AdSupport / AppTrackingTransparency / AdServices | ID iklan, izin pelacakan, atribusi | `ASIdentifierManager`, `ATTrackingManager` | Sedang di aplikasi beriklan; jawab jujur tanpa ID pelacakan | 5 |
| MetricKit | Metrik kinerja dan crash | `MXMetricManager`, payload | Rendah | 5 |
| DeviceCheck / App Attest | Bukti perangkat asli Apple | `DCAppAttestService`, device token | Rendah, tapi memblokir total aplikasi yang mewajibkannya | Tidak bisa |
| FileProvider | Penyedia berkas di Files | Extension domain, item, enumerator | Rendah | 5 |
| Accessibility (di dalam UIKit) | VoiceOver, Dynamic Type, kontras | `UIAccessibility`, trait, label/hint | Tinggi secara kewajiban; petakan ke aksesibilitas host sebisanya | 2–3 |

Framework khusus macOS (AppKit, dan sejenisnya) di luar cakupan:
target runtime ini aplikasi iOS, bukan macOS. Ekstensi aplikasi
(widget, share, notification service, dsb.) mengikuti framework
induknya, tetapi model proses ekstensi iOS sendiri baru masuk akal
setelah gelombang 2–3 stabil.

## Batas jujur

Bagian ini mengikat: tidak boleh dijanjikan ke pengguna sebagai
"nanti pasti bisa".

| Hal | Keadaan | Alasan |
|---|---|---|
| IPA App Store terenkripsi FairPlay | **Tidak akan pernah jalan** | Kunci dekripsi milik Apple; mendekripsi bukan clean-room dan bukan tujuan repo |
| App Attest, DeviceCheck, Secure Enclave | **Tidak bisa** | Bukti kriptografis perangkat Apple asli; memalsukannya adalah pemalsuan attestation, dan kunci enclave memang tidak keluar dari perangkat Apple |
| Apple Pay, transaksi StoreKit nyata, Sign in with Apple (sisi server), iCloud/CloudKit server, APNs push, iMessage, Game Center | **Tidak bisa** | Layanan server Apple yang mensyaratkan akun/perangkat Apple asli; subset lokalnya saja yang mungkin |
| API privat dan perilaku tak terdokumentasi | **Tidak dikerjakan** | Di luar permukaan publik; aplikasi yang bergantung padanya akan gagal secara jujur |
| WebKit penuh, Metal penuh, SwiftUI penuh | **Subset saja, bertahun-tahun** | Masing-masing sekelas proyek besar tersendiri; pemetaan ke WebView/GPU host mengubah semantik, shader MSL, dan hasil render |
| Kesetiaan piksel (font, metrik teks, animasi, warna) | **Mendekati, tidak identik** | Font dan renderer host berbeda; tanpa byte Apple hasil tidak akan sama persis |
| Identitas `iPhone19,7` | Label yang dilaporkan runtime | Berguna untuk konsistensi sysctl/UIDevice; bukan bukti perangkat Apple dan tidak lolos attestation apa pun |
| Aplikasi nyata pihak ketiga | **Per aplikasi, tidak dijanjikan** | Ribuan API, versi OS yang bergerak, dan ketergantungan server/DRM; kompatibilitas hanya seluas subset yang sudah ditulis dan diuji |

Pekerjaan ini sekelas Wine: fondasi loader sudah terbukti kecil dan
cepat (RSS ±1,4 MB), tetapi luas permukaan framework adalah pekerjaan
bertahun-tahun. Nilai katalog ini adalah urutannya — gelombang 1
membuka program non-UI, gelombang 2 membuka aplikasi GUI sederhana,
dan setiap gelombang berikutnya hanya dikerjakan bila frekuensi pakai
dan anggaran RAM 4 GB membenarkannya.

## Permukaan Swift dari missing Feather (2026-12-24)

Loader dry-run Feather: missing 4.257 → 0 dari 4.392 import
(chained fixups 18.892 bind / 59.158 rebase, RSS dry-run 8.760 KB).
Permukaan terdaftar: Swift stdlib+runtime 1.984, Foundation Swift 464,
SwiftUI 913, Combine/Network/Dispatch/CryptoKit 297, ObjC class/C/C++ 599.
Jujur: sebagian metadata descriptor nol dan handler default 0/NULL,
bukan semantik Swift/SwiftUI penuh; Feather belum terbukti jalan/frame.
Langkah berikutnya eksekusi ARM64 dan perbaiki crash pertama dari tracing.
