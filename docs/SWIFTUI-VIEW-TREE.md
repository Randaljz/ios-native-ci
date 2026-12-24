# SwiftUI view tree (model internal)

Model pohon view milik runtime sendiri untuk dikonsumsi renderer:
`src/ina_swiftui_view_tree.h` + `src/swiftui_view_tree.c`, bridge dari
proxy ObjC yang sudah ada di `src/swiftui_view_tree_bridge.c`.

## Batas jujur

- Ini **bukan** ABI SwiftUI. View SwiftUI asli adalah value type
  generik Swift yang layout-nya belum terbukti; tidak ada byte guest
  yang dibaca model ini.
- Satu-satunya jalur guest yang terbukti hari ini: proxy
  `INASwiftUIView` (Empty/Text/VStack/HStack/Spacer) → bridge →
  model → dump. Probe guest: `ina_swiftui_dump_proxy_tree()` di
  `guest/wave4.m`.
- Jenis lain di model (ZStack, Image, Button, List,
  NavigationStack, TabView, Group, Divider) adalah bentuk internal
  supaya renderer ditulis sekali terhadap shape stabil; **belum ada
  jalur guest yang membangunnya**.
- Bridge hanya membawa yang bisa dilaporkan proxy: kind, label Text,
  children, spacing stack, padding (jadi modifier). `fontSize` dan
  `foregroundColor` tidak punya getter di proxy, jadi tidak terbawa.

## Model

Node: kind, label, detail (mis. system name Image), spacing opsional,
alignment, daftar modifier berurutan sesuai urutan aplikasi
(duplikat dipertahankan — urutan itu semantik), children berurutan
insertion (= urutan render; ZStack belakang-ke-depan, TabView urutan
tab). Leaf (Text/Image/Spacer/Divider/Empty) menolak children;
Button boleh punya label child. Siklus, re-parent, kedalaman >128,
>1024 child, >64 modifier ditolak saat `ina_svt_add_child` /
`ina_svt_add_modifier`.

Traversal preorder dan postorder iteratif (tanpa rekursi), children
selalu urutan insertion. `ina_svt_flatten()` memberi array preorder
dengan `parent_index` yang selalu menunjuk ke belakang, untuk
renderer satu-pass.

## Format dump `ina-swiftui-tree/1`

Deterministik: pohon sama → byte sama (tanpa alamat, angka desimal
tetap 3 digit dibuang nol ekornya).

```
ina-swiftui-tree/1 nodes=5 depth=3
VStack spacing=8 mods=[padding(12)] children=2
  Text label="Halo Wave4" children=0
  HStack spacing=4 children=2
    Text label="Kiri" children=0
    Spacer children=0
```

Baris node: indentasi 2 spasi per level, nama kind, lalu field yang
terisi saja — `label="..."`, `detail="..."` (escape `\"`, `\\`,
`\n`, `\r`, `\t`, byte kontrol `\xNN`, UTF-8 lolos), `spacing=N`,
`align=nama`, `mods=[...]` berurutan aplikasi, `children=N`.
Modifier: `padding(8)`, `frame(100x-1)`, `opacity(0.5)`,
`foregroundColor(r,g,b,a)`, `background(...)`, `fontSize(20)`,
`cornerRadius(6)`, `hidden(true)`, `disabled(false)`.

## Test

`tests/swiftui_view_tree_test.c` (host, jalan di `tests/run.sh`):
pohon 13 node / depth 5 / 10 kind, urutan preorder+postorder persis,
flatten, modifier (urutan + clamp opacity), dump byte-persis dua
kali, escaping, penolakan leaf/siklus/re-parent, batas kedalaman.
