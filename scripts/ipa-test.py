#!/usr/bin/env python3
"""Uji manual satu IPA dari link (atau file lokal) di runtime ina.

    scripts/ipa-test.py <url-atau-path-ipa> [--run] [--out-dir DIR]

Alur: unduh (cap ukuran, sha256) -> ekstrak aman Payload/*.app ->
baca Info.plist -> cek cryptid Mach-O (cryptid != 0 = FairPlay,
berhenti, tidak dijalankan) -> ina-loader --dry-run dengan tracing
ina-trace/1 -> laporan ringkas: identitas app, cryptid, framework,
import, missing per kategori + contoh missing terbesar.

Exit code: 0 missing=0, 2 missing>0, 3 cryptid!=0, 1 error lain.
Hanya untuk IPA yang sah dimiliki/dibagikan pembuatnya (open-source /
resmi unencrypted); alat ini tidak membuka enkripsi FairPlay.
"""
import argparse, hashlib, json, os, plistlib, re, shutil, struct
import subprocess, sys, tempfile, urllib.request, zipfile
from collections import Counter

LC_ENCRYPTION_INFO_64 = 0x2C
CPU_ARM64 = 0x0100000C


def die(msg):
    print(f"ipa-test: {msg}", file=sys.stderr)
    raise SystemExit(1)


def download(url, dest, max_bytes):
    req = urllib.request.Request(url, headers={"User-Agent": "ina-ipa-test/1"})
    h = hashlib.sha256(); total = 0; last_mark = 0
    with urllib.request.urlopen(req, timeout=60) as r, open(dest, "wb") as f:
        clen = r.headers.get("Content-Length")
        if clen and int(clen) > max_bytes:
            die(f"IPA {int(clen)} B melebihi cap {max_bytes} B (--max-mb)")
        while True:
            chunk = r.read(1 << 20)
            if not chunk:
                break
            total += len(chunk)
            if total > max_bytes:
                die(f"unduhan melebihi cap {max_bytes} B (--max-mb)")
            h.update(chunk); f.write(chunk)
            if total - last_mark >= 32 << 20:
                last_mark = total
                print(f"  unduh {total/1e6:.0f} MB…", file=sys.stderr)
    return total, h.hexdigest()


def safe_extract(ipa, dest, max_extracted):
    """Ekstrak hanya Payload/; tolak zip-slip, symlink, dan zip-bomb."""
    total = 0
    with zipfile.ZipFile(ipa) as z:
        for info in z.infolist():
            name = info.filename
            if not name.startswith("Payload/") or name.endswith("/"):
                continue
            if ".." in name.split("/") or name.startswith("/"):
                continue
            if (info.external_attr >> 16) & 0o170000 == 0o120000:
                continue  # symlink: jangan diikuti
            total += info.file_size
            if total > max_extracted:
                die(f"isi IPA melebihi cap ekstrak {max_extracted} B")
            target = os.path.join(dest, name)
            if os.path.commonpath([dest, os.path.abspath(target)]) != dest:
                continue
            os.makedirs(os.path.dirname(target), exist_ok=True)
            with z.open(info) as src, open(target, "wb") as out:
                shutil.copyfileobj(src, out, 1 << 20)
    return total


def find_app(root):
    payload = os.path.join(root, "Payload")
    if not os.path.isdir(payload):
        die("bukan IPA: tidak ada Payload/")
    apps = [d for d in sorted(os.listdir(payload)) if d.endswith(".app")]
    if not apps:
        die("tidak ada Payload/<App>.app")
    return os.path.join(payload, apps[0])


def macho_info(path):
    """(cryptid|None, cputype, slice_offset, slice_size) untuk thin/fat."""
    with open(path, "rb") as f:
        head = f.read(8)
        if len(head) < 8:
            die("executable terlalu kecil, bukan Mach-O")
        magic_be = struct.unpack(">I", head[:4])[0]
        off, size = 0, os.path.getsize(path)
        if magic_be in (0xCAFEBABE, 0xCAFEBABF):  # fat: cari slice arm64
            n = struct.unpack(">I", head[4:8])[0]
            wide = magic_be == 0xCAFEBABF
            found = None
            for i in range(n):
                f.seek(8 + i * (32 if wide else 20))
                ent = f.read(32 if wide else 20)
                cputype = struct.unpack(">I", ent[:4])[0]
                if wide:
                    o, s = struct.unpack(">QQ", ent[8:24])
                else:
                    o, s = struct.unpack(">II", ent[8:16])
                if cputype == CPU_ARM64:
                    found = (o, s)
            if not found:
                die("Mach-O fat tanpa slice arm64")
            off, size = found
        f.seek(off)
        hdr = f.read(32)
        if len(hdr) < 32 or struct.unpack("<I", hdr[:4])[0] != 0xFEEDFACF:
            die("bukan Mach-O 64 (magic tidak cocok)")
        cputype, _, _, ncmds, sizeofcmds = struct.unpack("<IIIII", hdr[4:24])
        cmds = f.read(sizeofcmds)
    cryptid = None
    pos = 0
    for _ in range(ncmds):
        if pos + 8 > len(cmds):
            break
        cmd, cmdsize = struct.unpack("<II", cmds[pos:pos + 8])
        if cmdsize < 8:
            break
        if cmd == LC_ENCRYPTION_INFO_64 and pos + 20 <= len(cmds):
            cryptid = struct.unpack("<I", cmds[pos + 16:pos + 20])[0]
        pos += cmdsize
    return cryptid, cputype, off, size


def categorize(name):
    if "7SwiftUI" in name or "SwiftUI" in name:
        return "SwiftUI"
    if name.startswith(("_$s", "$s", "_$S", "$S")):
        return "Swift"
    if "_OBJC_CLASS_$_" in name or "_OBJC_METACLASS_$_" in name:
        return "ObjC class"
    if name.startswith("__Z"):
        return "C++"
    if "_objc_" in name or name.startswith("__objc"):
        return "ObjC runtime"
    return "C/other"


def main():
    ap = argparse.ArgumentParser(description="Uji link IPA: cryptid + missing")
    ap.add_argument("source", help="URL https IPA atau path file .ipa lokal")
    ap.add_argument("--loader", default=os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "..", "ina-loader"))
    ap.add_argument("--out-dir", default="ipa-test-out")
    ap.add_argument("--max-mb", type=int, default=512)
    ap.add_argument("--run", action="store_true",
                    help="sesudah dry-run bersih, jalankan guest (arm64 saja)")
    ap.add_argument("--timeout", type=int, default=120)
    a = ap.parse_args()

    work = tempfile.mkdtemp(prefix="ina-ipa-test-")
    report = {"source": a.source}
    try:
        if re.match(r"https?://", a.source):
            ipa = os.path.join(work, "app.ipa")
            print(f"Unduh {a.source}", file=sys.stderr)
            size, sha = download(a.source, ipa, a.max_mb << 20)
        else:
            ipa = a.source
            if not os.path.isfile(ipa):
                die(f"file tidak ada: {ipa}")
            data = open(ipa, "rb").read()
            size, sha = len(data), hashlib.sha256(data).hexdigest()
        report.update(ipa_bytes=size, sha256=sha)
        if not zipfile.is_zipfile(ipa):
            die("bukan IPA (zip)")

        root = os.path.join(work, "x")
        os.makedirs(root)
        extracted = safe_extract(ipa, root, max(2 << 30, a.max_mb << 21))
        app = find_app(root)
        info = {}
        plist = os.path.join(app, "Info.plist")
        if os.path.isfile(plist):
            try:
                info = plistlib.load(open(plist, "rb"))
            except Exception:
                pass
        exec_name = info.get("CFBundleExecutable") or os.path.basename(app)[:-4]
        exe = os.path.join(app, exec_name)
        if not os.path.isfile(exe):
            die(f"executable {exec_name} tidak ada di {os.path.basename(app)}")
        report["app"] = {
            "name": info.get("CFBundleDisplayName") or info.get("CFBundleName")
                    or os.path.basename(app)[:-4],
            "bundle_id": info.get("CFBundleIdentifier", ""),
            "version": info.get("CFBundleShortVersionString", ""),
            "executable": exec_name, "exe_bytes": os.path.getsize(exe),
            "extracted_bytes": extracted,
        }

        cryptid, cputype, off, slice_size = macho_info(exe)
        report["cryptid"] = cryptid
        report["arm64"] = cputype == CPU_ARM64
        print(f"App      : {report['app']['name']} "
              f"{report['app']['version']} ({report['app']['bundle_id']})")
        print(f"IPA      : {size:,} B sha256={sha[:16]}… "
              f"exe {report['app']['exe_bytes']:,} B")
        print(f"Cryptid  : {cryptid if cryptid is not None else 'tidak ada LC_ENCRYPTION_INFO_64 (dianggap 0)'}"
              f"  arm64={report['arm64']}")
        if not report["arm64"]:
            die("executable bukan arm64")
        if cryptid:
            report["verdict"] = "ENCRYPTED (FairPlay) — tidak dijalankan"
            print("Verdict  : ENCRYPTED (FairPlay) — berhenti, tidak dijalankan.")
            return finish(a, report, 3)

        guest = exe
        if off:  # fat: loader hanya thin, potong slice arm64-nya
            guest = os.path.join(work, "guest-arm64")
            with open(exe, "rb") as src, open(guest, "wb") as dst:
                src.seek(off)
                shutil.copyfileobj(src, dst, 1 << 20)
                dst.truncate(slice_size)

        loader = os.path.abspath(a.loader)
        if not os.path.isfile(loader):
            die(f"loader tidak ada: {loader} (build dulu: make ina-loader)")
        trace_path = os.path.join(work, "trace.json")
        env = dict(os.environ, INA_TRACE_PATH=trace_path)
        cmd = [loader, "--dry-run", guest]
        print(f"Loader   : {' '.join(cmd)}", file=sys.stderr)
        try:
            p = subprocess.run(cmd, capture_output=True, text=True,
                               timeout=a.timeout, env=env, cwd=work)
        except subprocess.TimeoutExpired:
            die(f"loader timeout {a.timeout} dtk")
        report["loader_rc"] = p.returncode
        report["loader_stderr_tail"] = p.stderr.strip().splitlines()[-5:]
        if not os.path.isfile(trace_path):
            print(p.stdout[-2000:], p.stderr[-2000:], file=sys.stderr)
            die("loader tidak menulis trace (crash sebelum tracing?)")
        trace = json.load(open(trace_path))
        missing = [m["name"] for m in trace.get("missing", [])]
        cats = Counter(categorize(m) for m in missing)
        report.update(
            frameworks=[f["name"] for f in trace.get("frameworks", [])],
            symbols=trace.get("totals", {}).get("symbols", 0),
            missing=len(missing), missing_by_category=dict(cats.most_common()),
            missing_names=missing,
            protection=trace.get("protection", {}),
            attestation=trace.get("attestation", {}),
            keychain=trace.get("keychain", {}),
        )
        print(f"Framework: {len(report['frameworks'])} "
              f"({', '.join(report['frameworks'][:12])}"
              f"{'…' if len(report['frameworks']) > 12 else ''})")
        print(f"Import   : {report['symbols']} simbol, "
              f"missing {len(missing)}")
        if cats:
            print("Missing  : " + ", ".join(f"{k} {v}" for k, v in cats.most_common()))
            for m in missing[:15]:
                print(f"  - {m}")
            if len(missing) > 15:
                print(f"  … +{len(missing) - 15} lagi (daftar penuh di report.json)")
        if trace.get("attestation", {}).get("app_attest"):
            print("Catatan  : App Attest terdeteksi — tidak bisa dipalsukan.")
        report["verdict"] = ("MISSING 0 — siap dicoba jalan" if not missing
                             else f"MISSING {len(missing)} — antre API berikutnya")
        print(f"Verdict  : {report['verdict']}")

        if a.run and not missing:
            print("Jalankan guest (timeout 30 dtk)…", file=sys.stderr)
            try:
                p = subprocess.run([loader, "-v", guest], capture_output=True,
                                   text=True, timeout=30, env=env, cwd=work)
                report["run_rc"] = p.returncode
                report["run_stderr_tail"] = p.stderr.strip().splitlines()[-10:]
                print(f"Run rc   : {p.returncode}")
            except subprocess.TimeoutExpired:
                report["run_rc"] = "timeout"
                print("Run rc   : timeout 30 dtk (guest mungkin menunggu UI)")
        return finish(a, report, 0 if not missing else 2,
                      trace_path=trace_path)
    finally:
        shutil.rmtree(work, ignore_errors=True)


def finish(a, report, code, trace_path=None):
    slug = re.sub(r"[^A-Za-z0-9_.-]+", "-",
                  report.get("app", {}).get("bundle_id") or "ipa")
    out = os.path.join(a.out_dir, slug)
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, "report.json"), "w") as f:
        json.dump(report, f, indent=2, ensure_ascii=False)
    if trace_path and os.path.isfile(trace_path):
        shutil.copy(trace_path, os.path.join(out, "trace.json"))
    print(f"Laporan  : {out}/report.json"
          + (f" + trace.json" if trace_path else ""))
    return code


if __name__ == "__main__":
    sys.exit(main())
