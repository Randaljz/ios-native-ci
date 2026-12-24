#!/usr/bin/env python3
"""Kirim hasil uji link IPA ke antrean missing Worker (tanpa token).

    scripts/ipa-test.py <url> --out-dir ipa-test-out   # hasilkan report.json
    scripts/ipa-queue-submit.py ipa-test-out/<bundle>/report.json

POST publik ke /api/ipa-queue: Worker memvalidasi (https, cryptid 0),
rate-limit, dedupe; GitHub Actions menariknya jadi issue missing-queue.
Tidak ada token GitHub/panel di sisi pengirim (APK memakai jalur yang sama
lewat QueueClient.java).
"""
import json, os, sys, urllib.error, urllib.request

WORKER = os.environ.get("TRACING_URL", "https://idroid-tracing.tbadfellas.workers.dev")


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 1
    report = json.load(open(sys.argv[1]))
    report.setdefault("submitted_by", "cli")
    req = urllib.request.Request(
        WORKER + "/api/ipa-queue", data=json.dumps(report).encode(), method="POST")
    req.add_header("Content-Type", "application/json")
    req.add_header("User-Agent", "ina-ipa-queue-submit/1")
    try:
        with urllib.request.urlopen(req, timeout=60) as r:
            print(r.status, r.read().decode())
            return 0
    except urllib.error.HTTPError as e:
        print(e.code, e.read().decode()[:1000], file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
