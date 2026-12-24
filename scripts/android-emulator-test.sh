#!/bin/sh
# Usable gate (consumer loop) for the Android emulator build.
# Usage: sh scripts/android-emulator-test.sh <apk-path>
#
# A user would: install the APK, tap "Jalankan Feather", see the
# Feather frame full-screen, tap another tab, then tap Add Source.
# Exit 0 only when every assert below passes; each assert is recorded
# in emu-out/gate-summary.txt and all evidence (logcat, result.txt,
# frame PNGs, UI dumps, screenshots) stays in emu-out/ for the
# workflow artifact upload, pass or fail.
#
# Asserts: APK installs; Feather button found and tapped; loader
# rc=0 (result.txt); frame PNG exists, is a real PNG, and is not
# small (>=400x900, >=4 KiB); result screenshot is a real PNG and
# not small (>=720x1280, >=8 KiB) and differs from the launch
# screen (frame overlay shown); frame-hits.json has >=2 distinct
# tabs and an "Add Source" button, all rects inside the frame with
# >=48pt touch targets; no raw SF-symbol icon name (globe.desk,
# square.grid.2x2, ...) is used as a drawn label/title/action;
# tapping another tab and tapping Add Source each register an
# INA_TOUCH hit, visibly change the screenshot (toast/highlight),
# and leave the app foregrounded with no crash/ANR in logcat.
set -u
APK=${1:?usage: android-emulator-test.sh <apk>}
PKG=dev.ina.iosnative
OUT=emu-out
mkdir -p "$OUT"
SUMMARY="$OUT/gate-summary.txt"
: > "$SUMMARY"
date > "$OUT/started.txt"
FAILURES=0

note() {
    echo "$*"
    echo "$*" >> "$SUMMARY"
}
pass() { note "PASS $1"; }
fail_assert() {
    FAILURES=$((FAILURES + 1))
    note "FAIL $1"
}

dump_ui() {
    # $1 = destination file (default ui.xml)
    adb shell uiautomator dump /sdcard/ina-ui.xml >/dev/null 2>&1 || return 1
    adb pull /sdcard/ina-ui.xml "${1:-$OUT/ui.xml}" >/dev/null 2>&1
}

pull_run_files() {
    adb exec-out run-as "$PKG" cat files/run/result.txt \
        > "$OUT/result.txt" 2>/dev/null || true
    adb exec-out run-as "$PKG" cat files/run/frame.png \
        > "$OUT/frame.png" 2>/dev/null || true
    adb exec-out run-as "$PKG" cat files/run/frame-after.png \
        > "$OUT/frame-after.png" 2>/dev/null || true
    adb exec-out run-as "$PKG" cat files/run/frame-hits.json \
        > "$OUT/frame-hits.json" 2>/dev/null || true
}

collect_evidence() {
    adb logcat -d > "$OUT/logcat.txt" 2>/dev/null || true
    adb exec-out screencap -p > "$OUT/screen-final.png" 2>/dev/null || true
    dump_ui "$OUT/ui-final.xml" || true
    pull_run_files
    ls -l "$OUT" > "$OUT/listing.txt" 2>/dev/null || true
    ls -l "$OUT" || true
}

die() {
    fail_assert "$1"
    collect_evidence
    note "EMULATOR FEATHER FAIL failures=$FAILURES"
    cat "$SUMMARY"
    exit 1
}

# png_check <file> <min-w> <min-h> <min-bytes>: prints "WxH bytes".
png_check() {
    python3 - "$1" "$2" "$3" "$4" <<'PYEOF'
import os, struct, sys
path, min_w, min_h, min_bytes = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4])
try:
    data = open(path, "rb").read()
except Exception as e:
    print("unreadable: %s" % e)
    sys.exit(1)
if len(data) < 24 or data[:8] != b"\x89PNG\r\n\x1a\n" or data[12:16] != b"IHDR":
    print("not a PNG (%d bytes)" % len(data))
    sys.exit(1)
w, h = struct.unpack(">II", data[16:24])
print("%dx%d %d bytes" % (w, h, len(data)))
if w < min_w or h < min_h or len(data) < min_bytes:
    print("too small: need >=%dx%d and >=%d bytes" % (min_w, min_h, min_bytes))
    sys.exit(1)
PYEOF
}

assert_png() {
    # $1 name, $2 file, $3 min-w, $4 min-h, $5 min-bytes
    if INFO=$(png_check "$2" "$3" "$4" "$5"); then
        pass "$1 $INFO"
    else
        fail_assert "$1 $INFO"
    fi
}

screenshot() {
    adb exec-out screencap -p > "$1" 2>/dev/null || true
}

# screenshots_differ <baseline> <candidate...>: a candidate must be a
# non-trivial PNG whose bytes differ from the baseline.
screenshots_differ() {
    python3 - "$@" <<'PYEOF'
import hashlib, os, sys
def digest(path):
    try:
        data = open(path, "rb").read()
    except Exception:
        return None, 0
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        return None, len(data)
    return hashlib.sha256(data).hexdigest(), len(data)
base, base_len = digest(sys.argv[1])
print("baseline %s %d bytes" % ((base or "invalid")[:12], base_len))
if not base:
    sys.exit(1)
for path in sys.argv[2:]:
    h, n = digest(path)
    print("%s %s %d bytes" % (path, (h or "invalid")[:12], n))
    if h and h != base and n >= 8192:
        sys.exit(0)
sys.exit(1)
PYEOF
}

foreground_ok() {
    PID=$(adb shell pidof "$PKG" 2>/dev/null | tr -d '\r')
    [ -n "$PID" ] || return 1
    if adb shell dumpsys activity activities 2>/dev/null \
        | grep -E "topResumedActivity|mResumedActivity" | grep -q "$PKG"; then
        return 0
    fi
    adb shell dumpsys window windows 2>/dev/null \
        | grep -E "mCurrentFocus|mFocusedApp" | grep -q "$PKG"
}

# crash_check <logcat-file>: scoped to this app (other apps' noise on
# a fresh emulator must not fail the gate).
crash_check() {
    python3 - "$1" "$PKG" <<'PYEOF'
import re, sys
try:
    lines = open(sys.argv[1], encoding="utf-8", errors="replace").read().splitlines()
except Exception:
    print("logcat unreadable")
    sys.exit(1)
pkg = sys.argv[2]
bad = []
for i, line in enumerate(lines):
    if "FATAL EXCEPTION" in line and any(pkg in x for x in lines[i:i + 20]):
        bad.append(line.strip())
    elif re.search(r"Process %s.*has died" % re.escape(pkg), line):
        bad.append(line.strip())
    elif "am_crash" in line and pkg in line:
        bad.append(line.strip())
    elif "ANR in %s" % pkg in line:
        bad.append(line.strip())
    elif re.search(r"SIG(SEGV|ABRT)", line) and re.search(r"ina|iosnative", line):
        bad.append(line.strip())
for line in bad[:10]:
    print(line)
sys.exit(1 if bad else 0)
PYEOF
}

touch_count() {
    # $1 = exact INA_TOUCH line fragment, e.g. "INA_TOUCH tab Library"
    adb logcat -d 2>/dev/null | grep -F -c "$1" || true
}

screen_size() {
    adb shell wm size 2>/dev/null | tr -d '\r' \
        | sed -n 's/.*: \([0-9][0-9]*x[0-9][0-9]*\).*/\1/p' | head -n 1
}

# tap_coords <kind> <mode> <value>: prints "x y label" for the hit
# rect mapped through the full-screen FIT_CENTER frame, like a finger.
# mode=contains: label contains value; mode=other: first tab that is
# not the value tab (prefer Library/Settings/Certificates/...).
tap_coords() {
    SIZE=$(screen_size)
    SW=${SIZE%x*}
    SH=${SIZE#*x}
    case "$SW$SH" in
        *[!0-9]*|"") echo "bad wm size: $SIZE" >&2; return 1 ;;
    esac
    python3 - "$OUT/frame-hits.json" "$1" "$2" "$3" "$SW" "$SH" <<'PYEOF'
import json, sys
hits_file, kind, mode, value = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
sw, sh = int(sys.argv[5]), int(sys.argv[6])
try:
    doc = json.load(open(hits_file))
    hits = doc["hits"]
    fw, fh = float(doc.get("width", 440)), float(doc.get("height", 956))
except Exception as e:
    print("frame-hits unreadable: %s" % e, file=sys.stderr)
    sys.exit(1)
cands = [h for h in hits if h.get("kind") == kind]
if mode == "contains":
    cands = [h for h in cands if value.lower() in h.get("label", "").lower()]
elif mode == "other":
    cands = [h for h in cands if h.get("label", "") != value]
    pref = ["Library", "Settings", "Certificates", "Home", "Search"]
    cands.sort(key=lambda h: pref.index(h["label"]) if h.get("label") in pref else len(pref))
if not cands:
    print("no %s hit matching %s %r" % (kind, mode, value), file=sys.stderr)
    sys.exit(1)
btn = cands[0]
scale = min(sw / fw, sh / fh)
ox, oy = (sw - fw * scale) / 2, (sh - fh * scale) / 2
print(int(ox + (btn["x"] + btn["w"] / 2) * scale),
      int(oy + (btn["y"] + btn["h"] / 2) * scale), btn["label"])
PYEOF
}

# tap_gate <name> <kind> <mode> <value>: tap the hit, then assert the
# touch registered, the UI visibly changed, and the app survived.
tap_gate() {
    NAME=$1
    KIND=$2
    BASELINE="$OUT/screen-before-$NAME.png"
    screenshot "$BASELINE"
    assert_png "screenshot-before-$NAME" "$BASELINE" 720 1280 8192
    TAPXY=$(tap_coords "$KIND" "$3" "$4") \
        || die "tap-$NAME target not found in frame-hits.json"
    # shellcheck disable=SC2086
    set -- $TAPXY
    TX=$1
    TY=$2
    shift 2
    LABEL="$*"
    note "tap $NAME: $KIND '$LABEL' at $TX $TY"
    BEFORE=$(touch_count "INA_TOUCH $KIND $LABEL")
    adb shell input tap "$TX" "$TY" || die "tap-$NAME adb input failed"
    # Toast (2s) + highlight (350ms) are the visible response; grab
    # several frames immediately, any one differing proves UI change.
    screenshot "$OUT/screen-$NAME-1.png"
    screenshot "$OUT/screen-$NAME-2.png"
    screenshot "$OUT/screen-$NAME-3.png"
    sleep 1
    dump_ui "$OUT/ui-$NAME.xml" || true
    adb logcat -d > "$OUT/logcat-$NAME.txt" 2>/dev/null || true
    AFTER=$(touch_count "INA_TOUCH $KIND $LABEL")
    if [ "$AFTER" -gt "$BEFORE" ] 2>/dev/null; then
        pass "touch-$NAME INA_TOUCH $KIND $LABEL ($BEFORE->$AFTER)"
    else
        fail_assert "touch-$NAME no INA_TOUCH $KIND $LABEL ($BEFORE->$AFTER)"
    fi
    if INFO=$(screenshots_differ "$BASELINE" \
        "$OUT/screen-$NAME-1.png" "$OUT/screen-$NAME-2.png" \
        "$OUT/screen-$NAME-3.png"); then
        pass "ui-changed-$NAME"
    else
        fail_assert "ui-changed-$NAME screenshot identical to baseline"
    fi
    echo "$INFO" >> "$OUT/ui-changed-$NAME.txt"
    if grep -qE "responding|Close app" "$OUT/ui-$NAME.xml" 2>/dev/null; then
        fail_assert "no-anr-dialog-$NAME ANR dialog visible"
    else
        pass "no-anr-dialog-$NAME"
    fi
    if crash_check "$OUT/logcat-$NAME.txt" > "$OUT/crash-$NAME.txt"; then
        pass "no-crash-$NAME"
    else
        fail_assert "no-crash-$NAME $(cat "$OUT/crash-$NAME.txt")"
    fi
    if foreground_ok; then
        pass "foreground-$NAME $PKG resumed"
    else
        fail_assert "foreground-$NAME $PKG not resumed/alive"
    fi
}

echo "== device =="
adb wait-for-device
adb shell getprop ro.product.cpu.abi
adb shell getprop ro.build.version.sdk
adb shell getprop ro.dalvik.vm.native.bridge || true

echo "== install =="
[ -s "$APK" ] || die "apk-file missing or empty: $APK"
pass "apk-file $APK $(wc -c < "$APK" | tr -d ' ') bytes"
adb install -r -g "$APK" || die "install adb install failed"
pass "install"
adb shell dumpsys package "$PKG" | grep -E "primaryCpuAbi|versionName" || true
if adb shell pm path "$PKG" 2>/dev/null | grep -q "package:"; then
    pass "installed-package $PKG"
else
    die "installed-package $PKG not found after install"
fi

adb logcat -c || true
echo "== launch =="
adb shell am start -W -n "$PKG/.MainActivity" || die "launch am start failed"
sleep 5
screenshot "$OUT/screen-launch.png"
assert_png "screenshot-launch" "$OUT/screen-launch.png" 720 1280 8192

find_text_tap() {
    python3 - "$OUT/ui.xml" "$1" <<'PYEOF'
import re, sys, html
try:
    x = open(sys.argv[1], encoding="utf-8", errors="replace").read()
except Exception:
    sys.exit(1)
for attr in ("text", "content-desc"):
    for m in re.finditer(attr + r'="([^"]*)"[^>]*bounds="\[(\d+),(\d+)\]\[(\d+),(\d+)\]"', x):
        if sys.argv[2] in html.unescape(m.group(1)):
            x1, y1, x2, y2 = map(int, m.groups()[1:])
            print((x1 + x2) // 2, (y1 + y2) // 2)
            sys.exit(0)
PYEOF
}

# Wait for the Feather button, dismissing launcher ANR dialogs and
# relaunching as needed (emulator first boot is noisy).
TAP=""
i=0
while [ $i -lt 24 ]; do
    i=$((i + 1))
    dump_ui || true
    TAP=$(find_text_tap "Jalankan Feather")
    [ -n "$TAP" ] && break
    for label in "Close app" "Wait" "OK"; do
        D=$(find_text_tap "$label")
        if [ -n "$D" ]; then
            echo "dismiss dialog: $label at $D"
            # shellcheck disable=SC2086
            adb shell input tap $D
            sleep 2
            break
        fi
    done
    if [ $((i % 4)) -eq 0 ]; then
        adb shell am start -n "$PKG/.MainActivity" >/dev/null 2>&1 || true
    fi
    sleep 3
done
cp "$OUT/ui.xml" "$OUT/ui-launch.xml" 2>/dev/null || true
[ -n "$TAP" ] || die "launch-button Jalankan Feather not found in UI hierarchy"
pass "launch-button Jalankan Feather at $TAP"
echo "tap Feather at $TAP"
# shellcheck disable=SC2086
adb shell input tap $TAP || die "tap-feather adb input failed"
pass "tap-feather"

echo "== wait for result (max 240s) =="
RESULT=""
i=0
while [ $i -lt 48 ]; do
    RESULT=$(adb exec-out run-as "$PKG" cat files/run/result.txt 2>/dev/null \
        | sed -n 's/^rc=\([^ ]*\) ms=\([0-9]*\).*/\1 \2/p')
    if [ -n "$RESULT" ]; then
        echo "poll $i result.txt rc/ms=$RESULT"
        break
    fi
    dump_ui || true
    RESULT=$(python3 - "$OUT/ui.xml" <<'PYEOF'
import re, sys, html
try:
    x = open(sys.argv[1], encoding="utf-8", errors="replace").read()
except Exception:
    sys.exit(0)
m = re.findall(r"selesai rc=(\S+) dalam (\d+) ms", html.unescape(x))
if m:
    print(m[-1][0], m[-1][1])
PYEOF
)
    echo "poll $i result='${RESULT}'"
    [ -n "$RESULT" ] && break
    i=$((i + 1))
    sleep 5
done
RC=$(echo "$RESULT" | awk '{print $1}')
MS=$(echo "$RESULT" | awk '{print $2}')
[ -n "$RC" ] || die "rc timeout waiting for Feather result (240s)"
if [ "$RC" = "0" ]; then
    pass "rc=0 ms=${MS:-unknown}"
else
    die "rc=$RC ms=${MS:-unknown} (expected rc=0)"
fi

# Capture the log UI before the full-screen overlay hides it (the
# drawn title/action lines live there), then let the overlay settle.
dump_ui "$OUT/ui-log.xml" || true
sleep 2
screenshot "$OUT/screen-result.png"
dump_ui "$OUT/ui-result.xml" || true
cp "$OUT/ui-result.xml" "$OUT/ui.xml" 2>/dev/null || true
pull_run_files
adb logcat -d > "$OUT/logcat.txt" 2>/dev/null || true

echo "== frame + screenshot asserts =="
if grep -q "^rc=0 " "$OUT/result.txt" 2>/dev/null; then
    pass "result-txt $(cat "$OUT/result.txt")"
else
    fail_assert "result-txt missing rc=0: $(cat "$OUT/result.txt" 2>/dev/null)"
fi
# Shown frame is frame-after.png when present, else frame.png; every
# non-empty frame must be a real, non-small PNG.
SHOWN=""
for f in frame.png frame-after.png; do
    if [ -s "$OUT/$f" ]; then
        assert_png "frame-$f" "$OUT/$f" 400 900 4096
        SHOWN=$f
    else
        note "absent $f"
    fi
done
[ -n "$SHOWN" ] || die "frame-png neither frame.png nor frame-after.png rendered"
pass "frame-png shown=$SHOWN"
assert_png "screenshot-result" "$OUT/screen-result.png" 720 1280 8192
if INFO=$(screenshots_differ "$OUT/screen-launch.png" "$OUT/screen-result.png"); then
    pass "frame-overlay-shown screenshot differs from launch"
else
    fail_assert "frame-overlay-shown screenshot identical to launch screen"
fi
echo "$INFO" >> "$OUT/ui-changed-result.txt"

echo "== frame-hits asserts =="
cat "$OUT/frame-hits.json" 2>/dev/null
echo
if python3 - "$OUT/frame-hits.json" > "$OUT/hits-check.txt" <<'PYEOF'
import json, sys
try:
    doc = json.load(open(sys.argv[1]))
    hits, fw, fh = doc["hits"], doc["width"], doc["height"]
except Exception as e:
    print("frame-hits.json unreadable: %s" % e)
    sys.exit(1)
problems = []
if fw < 400 or fh < 900:
    problems.append("frame rect space too small: %sx%s" % (fw, fh))
tabs = [h for h in hits if h.get("kind") == "tab"]
buttons = [h for h in hits if h.get("kind") == "button"]
labels = [h.get("label", "") for h in tabs]
if len(tabs) < 2:
    problems.append("need >=2 tabs, got %d" % len(tabs))
if len(set(labels)) != len(labels) or "" in labels:
    problems.append("tab labels not distinct/non-empty: %r" % labels)
if not any("add source" in h.get("label", "").lower() for h in buttons):
    problems.append("no Add Source button in %r" % [h.get("label") for h in buttons])
for h in hits:
    if h["x"] < 0 or h["y"] < 0 or h["x"] + h["w"] > fw or h["y"] + h["h"] > fh:
        problems.append("hit outside frame: %r" % h)
    if h["w"] < 48 or h["h"] < 48:
        problems.append("touch target <48pt: %r" % h)
print("tabs=%r buttons=%r frame=%sx%s" % (labels, [h.get("label") for h in buttons], fw, fh))
for p in problems:
    print(p)
sys.exit(1 if problems else 0)
PYEOF
then
    pass "frame-hits $(cat "$OUT/hits-check.txt")"
else
    fail_assert "frame-hits $(cat "$OUT/hits-check.txt")"
fi

# Raw SF-symbol names are icons, not labels: they must never be drawn
# as tab/button text or as the frame title/action. (They legitimately
# appear in debug log lines like systemImage=globe.desk, so only the
# drawn-label surfaces are checked, never the whole log.)
if python3 - "$OUT/frame-hits.json" "$OUT/ui-log.xml" "$OUT/ui-result.xml" \
    > "$OUT/raw-icon-check.txt" <<'PYEOF'
import html, json, re, sys
RAW = re.compile(r"^[a-z][a-z0-9]*(\.[a-z0-9]+)+$")
KNOWN = {"globe", "gearshape", "signature", "seal", "magnifyingglass",
         "house", "books", "checkmark", "square", "plus", "trash"}
def is_raw(label):
    label = (label or "").strip()
    return bool(RAW.match(label)) or label in KNOWN
drawn = []
try:
    drawn += [h.get("label", "") for h in json.load(open(sys.argv[1]))["hits"]]
except Exception:
    pass
ui = ""
for path in sys.argv[2:]:
    try:
        ui += html.unescape(open(path, encoding="utf-8", errors="replace").read())
    except Exception:
        pass
drawn += re.findall(r"render title=(\S+) tabs=", ui)
drawn += re.findall(r"frame rendered \d+x\d+ -> \S+ tabs=\d+ action=(\S+)", ui)
drawn += re.findall(r"Tab title=(\S+) systemImage=", ui)
bad = [d for d in drawn if is_raw(d)]
print("drawn labels=%r" % drawn)
if bad:
    print("raw icon names drawn as text: %r" % bad)
sys.exit(1 if bad else 0)
PYEOF
then
    pass "no-raw-icon-labels $(cat "$OUT/raw-icon-check.txt")"
else
    fail_assert "no-raw-icon-labels $(cat "$OUT/raw-icon-check.txt")"
fi

# Dismiss Android immersive "Viewing full screen" hint if present:
# it steals focus from the sheet EditText.
dump_ui "$OUT/ui-hint.xml" || true
cp "$OUT/ui-hint.xml" "$OUT/ui.xml" 2>/dev/null || true
GOTIT=$(find_text_tap "Got it")
if [ -n "$GOTIT" ]; then
    note "dismiss fullscreen hint at $GOTIT"
    # shellcheck disable=SC2086
    adb shell input tap $GOTIT || true
    sleep 2
fi

echo "== dark frame assert =="
# Feather normal UI is dark: mean luminance of frame.png must be low.
if python3 - "$OUT/frame.png" > "$OUT/dark-check.txt" <<'PYEOF'
import struct, sys, zlib
data = open(sys.argv[1], "rb").read()
pos, idat, w, h = 8, b"", 0, 0
while pos < len(data):
    ln = struct.unpack(">I", data[pos:pos+4])[0]
    typ = data[pos+4:pos+8]
    if typ == b"IHDR":
        w, h = struct.unpack(">II", data[pos+8:pos+16])
    elif typ == b"IDAT":
        idat += data[pos+8:pos+8+ln]
    pos += 12 + ln
raw = zlib.decompress(idat)
stride = 1 + w * 4
total, n, prev = 0, 0, bytearray(w * 4)
for y in range(h):
    row = bytearray(raw[y*stride+1:(y+1)*stride])
    ft = raw[y*stride]
    for i in range(len(row)):
        a = row[i-4] if i >= 4 else 0
        b = prev[i]
        c = prev[i-4] if i >= 4 else 0
        if ft == 1: row[i] = (row[i] + a) & 255
        elif ft == 2: row[i] = (row[i] + b) & 255
        elif ft == 3: row[i] = (row[i] + (a + b) // 2) & 255
        elif ft == 4:
            pp = a + b - c
            pa, pb, pc = abs(pp-a), abs(pp-b), abs(pp-c)
            pr = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
            row[i] = (row[i] + pr) & 255
    prev = row
    if y % 8 == 0:
        for x in range(0, w, 8):
            r, g, bb = row[x*4:x*4+3]
            total += 0.2126*r + 0.7152*g + 0.0722*bb
            n += 1
mean = total / max(n, 1)
print("frame %dx%d mean-luminance %.1f" % (w, h, mean))
sys.exit(0 if mean < 70 else 1)
PYEOF
then
    pass "dark-frame $(cat "$OUT/dark-check.txt")"
else
    fail_assert "dark-frame $(cat "$OUT/dark-check.txt")"
fi

refresh_hits() {
    pull_run_files
    cat "$OUT/frame-hits.json" 2>/dev/null; echo
}
# assert_state <selected> <sheet:true/false> <min-sources>
assert_state() {
    if python3 - "$OUT/frame-hits.json" "$1" "$2" "$3" > "$OUT/state-check.txt" <<'PYEOF'
import json, sys
doc = json.load(open(sys.argv[1]))
sel, sheet, src = doc.get("selected"), doc.get("sheet"), doc.get("sources", 0)
print("selected=%r sheet=%r sources=%r theme=%r" % (sel, sheet, src, doc.get("theme")))
ok = sel == sys.argv[2] and str(sheet).lower() == sys.argv[3] and src >= int(sys.argv[4])
sys.exit(0 if ok else 1)
PYEOF
    then
        pass "state selected=$1 sheet=$2 sources>=$3 ($(cat "$OUT/state-check.txt"))"
    else
        fail_assert "state want selected=$1 sheet=$2 sources>=$3 got $(cat "$OUT/state-check.txt")"
    fi
}

echo "== tab switches content: Library, back to Sources =="
tap_gate "tab-library" tab contains "Library"
sleep 2
refresh_hits
assert_state "Library" "false" "0"
screenshot "$OUT/screen-library.png"
assert_png "screenshot-library" "$OUT/screen-library.png" 720 1280 8192
tap_gate "tab-sources" tab contains "Sources"
sleep 2
refresh_hits
assert_state "Sources" "false" "0"

echo "== Add Source form: open, type URL, submit =="
tap_gate "add-source" button contains "Add Source"
sleep 2
refresh_hits
assert_state "Sources" "true" "0"
screenshot "$OUT/screen-sheet.png"
assert_png "screenshot-sheet" "$OUT/screen-sheet.png" 720 1280 8192
# Tap the URL field (host EditText over the native field rect), type.
FIELDXY=$(tap_coords field contains "Source URL" | cut -d" " -f1,2) || die "field target not found"
note "tap field at $FIELDXY"
# shellcheck disable=SC2086
adb shell input tap $FIELDXY || true
sleep 2
adb shell 'input text https://example.com/repo.json' || true
sleep 1
screenshot "$OUT/screen-typed.png"
# Keyboard Done/Enter submits (native Add is under the keyboard).
adb shell input keyevent KEYCODE_ENTER || true
sleep 3
refresh_hits
refresh_hits
assert_state "Sources" "false" "1"
screenshot "$OUT/screen-added.png"

echo "== final evidence =="
collect_evidence
if crash_check "$OUT/logcat.txt" > "$OUT/crash-final.txt"; then
    pass "no-crash-final"
else
    fail_assert "no-crash-final $(cat "$OUT/crash-final.txt")"
fi
if foreground_ok; then
    pass "foreground-final $PKG resumed"
else
    fail_assert "foreground-final $PKG not resumed/alive"
fi
python3 - "$OUT/ui-result.xml" > "$OUT/ui-text.txt" <<'PYEOF' || true
import re, sys, html
try:
    x = open(sys.argv[1], encoding="utf-8", errors="replace").read()
except Exception:
    sys.exit(0)
for m in re.finditer(r'text="([^"]*)"', x):
    t = html.unescape(m.group(1))
    if t.strip():
        print(t)
PYEOF
echo "--- UI log tail ---"
tail -n 60 "$OUT/ui-text.txt" 2>/dev/null || true
echo "--- logcat crash lines ---"
grep -iE "FATAL|signal|abort|crash|ina-loader|INA_TOUCH" "$OUT/logcat.txt" \
    | tail -n 30 || true
date > "$OUT/finished.txt"

echo "--- gate summary ---"
cat "$SUMMARY"
if [ "$FAILURES" -eq 0 ]; then
    note "EMULATOR FEATHER PASS"
    exit 0
fi
note "EMULATOR FEATHER FAIL failures=$FAILURES"
exit 1
