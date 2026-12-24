#!/usr/bin/env python3
"""Tarik antrean missing IPA dari Worker tracing -> issue GitHub.

    scripts/ipa-queue-sync.py [--dry-run]

Auth Worker (salah satu, tanpa token di APK):
- GitHub Actions: OIDC (ACTIONS_ID_TOKEN_REQUEST_URL/TOKEN, audience
  idroid-tracing-queue) — workflow .github/workflows/ipa-missing-queue.yml.
- Lokal Muse: PANEL_TOKEN env atau --panel-token-file PATH (mode 600).

Auth GitHub: GH_TOKEN / GITHUB_TOKEN env (di Actions: github.token bawaan,
permissions issues:write). Repo: GITHUB_REPOSITORY, default
Randaljz/ios-native-android. Item pending dibuatkan issue berlabel
missing-queue; item yang issue-nya sudah ada dapat komentar update.
Sesudah issue jadi, item di-ACK ke Worker supaya tidak dobel.
"""
import argparse, json, os, sys, urllib.error, urllib.request

WORKER = os.environ.get("TRACING_URL", "https://idroid-tracing.tbadfellas.workers.dev")
REPO = os.environ.get("GITHUB_REPOSITORY", "Randaljz/ios-native-android")
UA = {"User-Agent": "ina-ipa-queue-sync/1"}


def call(url, method="GET", body=None, headers=None):
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(url, data=data, method=method)
    for k, v in {**UA, **(headers or {})}.items():
        req.add_header(k, v)
    if data:
        req.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(req, timeout=60) as r:
            text = r.read().decode() or "{}"
            return r.status, json.loads(text)
    except urllib.error.HTTPError as e:
        text = e.read().decode()[:1000]
        try:
            return e.code, json.loads(text or "{}")
        except json.JSONDecodeError:
            return e.code, {"error": text}


def worker_headers(args):
    token = os.environ.get("PANEL_TOKEN", "")
    if not token and args.panel_token_file:
        token = open(args.panel_token_file).read().strip()
    if token:
        return {"x-panel-token": token}
    url = os.environ.get("ACTIONS_ID_TOKEN_REQUEST_URL", "")
    req_token = os.environ.get("ACTIONS_ID_TOKEN_REQUEST_TOKEN", "")
    if url and req_token:
        sep = "&" if "?" in url else "?"
        status, data = call(url + sep + "audience=idroid-tracing-queue",
                            headers={"Authorization": "Bearer " + req_token})
        if status == 200 and data.get("value"):
            return {"Authorization": "Bearer " + data["value"]}
        raise SystemExit(f"OIDC GitHub gagal: HTTP {status}")
    raise SystemExit("tidak ada auth Worker: PANEL_TOKEN/--panel-token-file atau OIDC Actions")


def gh_headers():
    token = os.environ.get("GH_TOKEN") or os.environ.get("GITHUB_TOKEN", "")
    if not token:
        raise SystemExit("GH_TOKEN/GITHUB_TOKEN tidak ada")
    return {"Authorization": "Bearer " + token,
            "Accept": "application/vnd.github+json",
            "X-GitHub-Api-Version": "2022-11-28"}


def esc(text):
    return str(text or "").replace("`", "'").replace("<", "&lt;").replace(">", "&gt;")


def issue_body(item, update=False):
    app = item.get("app") or {}
    cats = item.get("missing_by_category") or {}
    names = item.get("missing_names") or []
    shown = names[:800]
    lines = [
        ("Update antrean missing (uji ulang, jumlah berubah)." if update
         else "Antrean missing otomatis dari uji link IPA (APK/CLI -> Worker tracing)."),
        "",
        f"- App: **{esc(app.get('name'))}** {esc(app.get('version'))} (`{esc(app.get('bundle_id'))}`)",
        f"- Sumber IPA: {item.get('source_url')}",
        f"- Cryptid: {item.get('cryptid')} · IPA: {item.get('ipa_bytes')} B"
        + (f" · sha256 `{item['sha256']}`" if item.get("sha256") else ""),
        f"- Import: {item.get('symbols')} simbol · **missing: {item.get('missing_count')}**",
        "- Kategori: " + (", ".join(f"{esc(k)} {v}" for k, v in cats.items()) or "-"),
        f"- Framework ({len(item.get('frameworks') or [])}): "
        + ", ".join(esc(f) for f in (item.get("frameworks") or [])[:40]),
        f"- Queue id: `{item.get('id')}` · submissions: {item.get('submissions')}"
        f" · terakhir: {item.get('last_seen_at')}",
        "",
        f"<details><summary>Daftar missing ({len(shown)} dari {len(names)})</summary>",
        "",
        "```",
        *shown,
        "```",
        "</details>",
        "",
        "Kerjakan permukaan API ini di runtime clean-room, lalu uji ulang link yang sama;",
        "hasil uji ulang masuk antrean yang sama (dedupe) dan mengomentari issue ini.",
        f"<!-- ina-queue:{item.get('id')} -->",
    ]
    return "\n".join(lines)[:60000]


def main():
    ap = argparse.ArgumentParser(description="Sinkron antrean missing IPA ke GitHub issue")
    ap.add_argument("--panel-token-file", default="")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    wh = worker_headers(args)
    status, data = call(WORKER + "/api/ipa-queue/pending", headers=wh)
    if status != 200:
        raise SystemExit(f"tarik pending gagal HTTP {status}: {data}")
    pending = data.get("pending") or []
    print(f"pending: {len(pending)}")
    if not pending:
        return 0
    gh = gh_headers() if not args.dry_run else {}
    if not args.dry_run:
        # Label antrean; 422 = sudah ada, abaikan.
        call(f"https://api.github.com/repos/{REPO}/labels", "POST",
             {"name": "missing-queue", "color": "d93f0b",
              "description": "Antrean simbol missing dari uji link IPA"}, gh)
    for item in pending:
        app = item.get("app") or {}
        title = (f"[missing] {app.get('name') or 'IPA'} {app.get('version') or ''} "
                 f"— {item.get('missing_count')} simbol").strip()
        if args.dry_run:
            print(f"DRY {item['id']} {title} issue={item.get('issue_number')}")
            continue
        if item.get("issue_number"):
            status, resp = call(
                f"https://api.github.com/repos/{REPO}/issues/{item['issue_number']}/comments",
                "POST", {"body": issue_body(item, update=True)}, gh)
            issue_number, issue_url = item["issue_number"], item.get("issue_url")
        else:
            status, resp = call(f"https://api.github.com/repos/{REPO}/issues", "POST",
                                {"title": title[:240], "body": issue_body(item),
                                 "labels": ["missing-queue"]}, gh)
            issue_number, issue_url = resp.get("number"), resp.get("html_url")
        if status not in (200, 201) or not issue_number:
            print(f"GAGAL {item['id']}: HTTP {status} {str(resp)[:300]}", file=sys.stderr)
            continue
        status, resp = call(f"{WORKER}/api/ipa-queue/{item['id']}/ack", "POST",
                            {"issue_number": issue_number, "issue_url": issue_url}, wh)
        print(f"OK {item['id']} -> issue #{issue_number} {issue_url} ack={status}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
