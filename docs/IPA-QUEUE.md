# Antrean missing IPA otomatis (APK -> Worker -> GitHub issue)

Hasil uji link IPA otomatis jadi antrean kerja Muse di GitHub, tanpa token
di APK dan tanpa PAT jangka panjang di mana pun.

```
APK (QueueClient.java) / CLI (scripts/ipa-queue-submit.py)
  POST /api/ipa-queue            publik, tanpa token
        |
Worker idroid-tracing (tbadfellas akun 6)
  validasi https + cryptid 0, rate-limit per IP, dedupe
  bundle+versi+sha256, simpan pending di KV
        |
GitHub Actions ipa-missing-queue (cron 15 mnt + manual)
  tarik pending via OIDC GitHub (audience idroid-tracing-queue,
  hanya workflow ini di main repo ini), buat/komentari issue
  label missing-queue dengan GITHUB_TOKEN bawaan, ACK ke Worker
        |
Muse mengerjakan issue -> uji ulang link sama -> dedupe mengomentari
issue yang sama bila jumlah missing berubah.
```

## Aturan

- Hanya IPA sah unencrypted: `cryptid != 0` (FairPlay) ditolak Worker (422),
  tidak pernah jadi issue.
- Payload maks 512 KB, missing maks 3.000 nama, charset simbol Mach-O saja;
  field tak dikenal dibuang Worker.
- Rate-limit: 20 item baru/jam/IP, 200/hari global. Dedupe tidak kena limit.
- Missing 0 disimpan sebagai `no-missing`, tidak dibuatkan issue.
- Penarik antrean: OIDC Actions workflow ini saja, atau panel token
  (Muse lokal: `scripts/ipa-queue-sync.py --panel-token-file <file>`).
- APK tidak membawa token GitHub/panel; Worker tidak menyimpan PAT.

## Pemakaian

- APK: sesudah dry-run uji link, panggil dari thread latar
  `QueueClient.submit(url, cryptid, traceFile)` dan tampilkan hasilnya di log.
- CLI: `scripts/ipa-test.py <url>` lalu
  `scripts/ipa-queue-submit.py ipa-test-out/<bundle>/report.json`.
- Sync manual sekarang juga: Actions -> ipa-missing-queue -> Run workflow,
  atau lokal dengan panel token + `GH_TOKEN`.
