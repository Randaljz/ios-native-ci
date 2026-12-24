#!/bin/sh
set -eu
echo "== host: $(uname -m)"
echo "== host unit: SwiftUI view-tree model =="
cc -O2 -Wall -Wextra -Werror -o /tmp/ina-svt-test \
    tests/swiftui_view_tree_test.c src/swiftui_view_tree.c
/tmp/ina-svt-test
echo "== host unit: common SwiftUI/AppIntents surface =="
cc -O2 -Wall -Wextra -Werror -o /tmp/ina-suic-test \
    tests/swiftui_common_test.c src/swiftui_common.c
/tmp/ina-suic-test
echo "== touch core host test (any arch):"
${CC:-cc} -O2 -Wall -Wextra -o /tmp/ina-touch-host-test \
    tests/touch_host_test.c src/touch.c -lm
/tmp/ina-touch-host-test
echo "== touch dispatch host test (real uikit.c, any arch):"
${CC:-cc} -O0 -w -pthread -o /tmp/ina-touch-dispatch-host-test \
    tests/touch_dispatch_host_test.c \
    $(ls src/*.c | grep -v 'src/loader.c') -lm -ldl
/tmp/ina-touch-dispatch-host-test
echo "== host unit: view-tree -> renderer -> touch pipeline =="
cc -O2 -Wall -Wextra -Werror -o /tmp/ina-pipeline-test tests/pipeline_host_test.c src/ina_pipeline.c src/ina_feather_layout.c src/swiftui_view_tree.c src/ina_text_layout.c -lm
/tmp/ina-pipeline-test
echo "== host unit: Feather full-screen layout =="
cc -O2 -Wall -Wextra -Werror -o /tmp/ina-feather-layout-test tests/feather_layout_test.c src/ina_feather_layout.c src/ina_text_layout.c -lm
/tmp/ina-feather-layout-test /tmp/ina-feather-440x956.png
echo "== catalog C/ObjC host test (any arch):"
${CC:-cc} -O0 -w -pthread -o /tmp/ina-catalog-c-objc-host-test \
    tests/catalog_c_objc_host_test.c \
    $(ls src/*.c | grep -v 'src/loader.c') -lm -ldl
/tmp/ina-catalog-c-objc-host-test
echo "== guest file type:"
file guest/hello || true
echo "== dry-run (parse + bind, no execute):"
./ina-loader --dry-run -v guest/hello
echo "== dry-run ObjC guest (chained fixups + classlist):"
./ina-loader --dry-run -v guest/objc
echo "== dry-run wave2 guest (dispatch/CF/Swift/UIKit):"
./ina-loader --dry-run -v guest/wave2
echo "== dry-run wave2b guest (HTTPS/ImageIO/keychain/layout):"
INA_TRACE_PATH=trace.json ./ina-loader --dry-run -v guest/wave2b
python3 - <<'PYEOF3'
import json
r = json.load(open('trace.json'))
assert r['format'] == 'ina-trace/1', r['format']
assert r['frameworks'], 'frameworks recorded'
assert r['symbols'] and r['api_calls'], 'symbols/api recorded'
assert r['protection']['cryptid'] == 0 and not r['protection']['fairplay']
assert 'keychain' in r and 'attestation' in r and 'private_services' in r
print('trace ok:', r['totals'], 'keychain', r['keychain']['used'])
PYEOF3
echo "== dry-run wave3 guest (AV/Photos/Location/Map/CoreData/Web/Metal/Motion/Notify/BG):"
./ina-loader --dry-run -v guest/wave3
echo "== dry-run wave4 guest:"
./ina-loader --dry-run -v guest/wave4
echo "== Scene/WindowGroup host unit test:"
cc -O2 -Wall -Wextra -o /tmp/ina-scene-test tests/scene_windowgroup_test.c src/swiftui_scene.c -pthread
/tmp/ina-scene-test
echo "== dry-run scene guest (WindowGroup/buildBlock symbols):"
./ina-loader --dry-run -v guest/scene
echo "== dry-run touch guest (hit-test/down/move/up/cancel):"
./ina-loader --dry-run -v guest/touch
echo "== unknown symbol must be refused:"
if ./ina-loader --dry-run guest/unknown 2>unknown.log; then
  echo "FAIL: unknown symbol guest was accepted"; exit 1
fi
grep -q "ina_missing_symbol" unknown.log
echo "refused as expected:"; cat unknown.log
echo "== loader formats (dyld-info/chained/fat/trace-cap synthetic):"
python3 tests/loader_formats_test.py ./ina-loader
echo "== ELF must be refused:"
if ./ina-loader --dry-run ./ina-loader 2>elf.log; then
  echo "FAIL: ELF accepted as Mach-O"; exit 1
fi
cat elf.log
if [ "$(uname -m)" = "aarch64" ]; then
  echo "== native execute on arm64:"
  set +e
  ./ina-loader guest/hello >hello.out 2>hello.err
  rc=$?
  set -e
  cat hello.out; cat hello.err
  grep -q "model=iPhone19,7" hello.out
  grep -q "PASS" hello.out
  rss=$(sed -n 's/peak_rss_kb=//p' hello.err)
  echo "peak RSS: ${rss} KB (budget 524288 KB = 512 MB, target HP RAM 4GB)"
  [ -n "$rss" ] && [ "$rss" -lt 524288 ] || { echo "FAIL: RSS over budget"; exit 1; }
  [ "$rc" = "7" ] || { echo "FAIL: exit code $rc != 7"; exit 1; }
  echo "native execute ok, exit code 7 as designed"
  echo "== native execute ObjC/Foundation guest:"
  INA_DEFAULTS_PATH=/tmp/ina-defaults-test.json ./ina-loader -v guest/objc >objc.out 2>objc.err
  cat objc.out; cat objc.err
  grep -q "halo Nimda" objc.out
  grep -q "OBJC PASS" objc.out
  rss=$(sed -n 's/peak_rss_kb=//p' objc.err)
  echo "ObjC guest peak RSS: ${rss} KB (budget 524288 KB)"
  [ -n "$rss" ] && [ "$rss" -lt 524288 ] || { echo "FAIL: RSS over budget"; exit 1; }
  echo "== native execute wave2 UIKit guest:"
  INA_FRAME_PNG=frame.png INA_FRAME_AFTER_PNG=frame-after.png \
      ./ina-loader -v guest/wave2 >wave2.out 2>wave2.err
  cat wave2.out; cat wave2.err
  grep -q "WAVE2 PASS" wave2.out
  grep -q "button tapped" wave2.out
  rss=$(sed -n 's/peak_rss_kb=//p' wave2.err)
  echo "wave2 guest peak RSS: ${rss} KB (budget 524288 KB)"
  [ -n "$rss" ] && [ "$rss" -lt 524288 ] || { echo "FAIL: RSS over budget"; exit 1; }
  python3 - <<'PYEOF'
import struct, zlib
def read_png(path):
    data = open(path, 'rb').read()
    assert data[:8] == b'\x89PNG\r\n\x1a\n', path
    pos, idat, w, h = 8, b'', 0, 0
    while pos < len(data):
        length = struct.unpack('>I', data[pos:pos+4])[0]
        typ = data[pos+4:pos+8]
        chunk = data[pos+8:pos+8+length]
        if typ == b'IHDR':
            w, h = struct.unpack('>II', chunk[:8])
        elif typ == b'IDAT':
            idat += chunk
        pos += 12 + length
    raw = zlib.decompress(idat)
    assert len(raw) == h * (1 + w * 4), (path, len(raw), w, h)
    return w, h, raw
w1, h1, raw1 = read_png('frame.png')
w2, h2, raw2 = read_png('frame-after.png')
assert (w1, h1) == (440, 956), (w1, h1)
assert (w2, h2) == (440, 956), (w2, h2)
assert raw1 != raw2, 'frame must change after tap'
# button area must contain system-blue pixels in first frame
stride = 1 + w1 * 4
blue = 0
for y in range(240, 296):
    row = raw1[y*stride+1:(y+1)*stride]
    for x in range(110, 330):
        r, g, b, a = row[x*4:x*4+4]
        if b > 200 and r < 80:
            blue += 1
assert blue > 1000, blue
print(f'PNG evidence ok: {w1}x{h1}, blue button pixels={blue}, frame changed after tap')
PYEOF
  echo "== native execute wave2b guest (HTTPS/ImageIO/keychain/layout):"
  INA_FRAME_PNG=frame2b.png INA_FRAME_AFTER_PNG=frame2b-after.png \
  INA_KEYCHAIN_PATH=/tmp/ina-keychain-test.json \
      ./ina-loader -v guest/wave2b >wave2b.out 2>wave2b.err
  cat wave2b.out; cat wave2b.err
  grep -q "WAVE2B PASS" wave2b.out
  grep -q "HTTPS fetch status 200" wave2b.out
  grep -q "keychain roundtrip" wave2b.out
  grep -q "auto layout anchors frame" wave2b.out
  rss=$(sed -n 's/peak_rss_kb=//p' wave2b.err)
  echo "wave2b guest peak RSS: ${rss} KB (budget 524288 KB)"
  [ -n "$rss" ] && [ "$rss" -lt 524288 ] || { echo "FAIL: RSS over budget"; exit 1; }
  python3 - <<'PYEOF2'
import struct, zlib
def read_png(path):
    data = open(path, 'rb').read()
    assert data[:8] == b'\x89PNG\r\n\x1a\n', path
    pos, idat, w, h = 8, b'', 0, 0
    while pos < len(data):
        length = struct.unpack('>I', data[pos:pos+4])[0]
        typ = data[pos+4:pos+8]
        chunk = data[pos+8:pos+8+length]
        if typ == b'IHDR': w, h = struct.unpack('>II', chunk[:8])
        elif typ == b'IDAT': idat += chunk
        pos += 12 + length
    raw = zlib.decompress(idat)
    return w, h, raw
w, h, raw = read_png('frame2b.png')
assert (w, h) == (440, 956), (w, h)
stride = 1 + w * 4
red = blue = 0
for y in range(h):
    row = raw[y*stride+1:(y+1)*stride]
    for x in range(w):
        r, g, b, a = row[x*4:x*4+4]
        if r > 200 and g < 80 and b < 80: red += 1
        if b > 200 and r < 80 and g < 80: blue += 1
assert red > 5000 and blue > 5000, (red, blue)
print(f'wave2b PNG evidence ok: {w}x{h}, red={red}, blue={blue}')
PYEOF2
  echo "== native execute wave3 guest:"
  mkdir -p /tmp/ina-photos-fixture /tmp/ina-coredata-test
  printf 'x' > /tmp/ina-photos-fixture/foto.jpg
  INA_PHOTOS_DIR=/tmp/ina-photos-fixture INA_LOCATION="-6.2,106.8" \
  INA_ACCELEROMETER="0,0,-1" INA_COREDATA_DIR=/tmp/ina-coredata-test \
      ./ina-loader -v guest/wave3 >wave3.out 2>wave3.err
  cat wave3.out; cat wave3.err
  grep -q "WAVE3 PASS" wave3.out
  rss=$(sed -n 's/peak_rss_kb=//p' wave3.err)
  echo "wave3 guest peak RSS: ${rss} KB (budget 524288 KB)"
  [ -n "$rss" ] && [ "$rss" -lt 524288 ] || { echo "FAIL: RSS over budget"; exit 1; }
echo "== native execute wave4 guest:"
  printf '{"inputs":["x"],"outputs":["score"],"weights":{"score":{"x":2.0}},"bias":{"score":0.5}}' > /tmp/ina-wave4-model.json
  ./ina-loader -v guest/wave4 >wave4.out 2>wave4.err
  cat wave4.out; cat wave4.err
  grep -q "WAVE4 PASS" wave4.out
  rss=$(sed -n 's/peak_rss_kb=//p' wave4.err)
  echo "wave4 guest peak RSS: ${rss} KB (budget 524288 KB)"
  [ -n "$rss" ] && [ "$rss" -lt 524288 ] || { echo "FAIL: RSS over budget"; exit 1; }
  echo "== native execute scene guest (WindowGroup/buildBlock ABI):"
  set +e
  ./ina-loader -v guest/scene >scene.out 2>scene.err
  scene_rc=$?
  set -e
  cat scene.out; cat scene.err
  echo "scene guest rc=$scene_rc"
  [ "$scene_rc" = "0" ] || { echo "FAIL: scene guest rc $scene_rc"; exit 1; }
  grep -q "SCENE PASS" scene.out
  grep -q "WindowGroup registered" scene.err
  echo "== native execute touch guest:"
  ./ina-loader -v guest/touch >touch.out 2>touch.err
  cat touch.out; cat touch.err
  grep -q "TOUCH PASS" touch.out
  rss=$(sed -n 's/peak_rss_kb=//p' touch.err)
  echo "touch guest peak RSS: ${rss} KB (budget 524288 KB)"
  [ -n "$rss" ] && [ "$rss" -lt 524288 ] || { echo "FAIL: RSS over budget"; exit 1; }
  echo "== touch script inside button (normalized) via UIApplicationMain:"
  INA_TOUCH_SCRIPT="down:0.5,0.2803n;up:0.5,0.2803n" \
      ./ina-loader guest/wave2 >touch-script-in.out 2>touch-script-in.err
  grep -q "button tapped" touch-script-in.out
  echo "== touch script outside button must not tap:"
  set +e
  INA_TOUCH_SCRIPT="down:400,900;up:400,900" \
      ./ina-loader guest/wave2 >touch-script-out.out 2>touch-script-out.err
  set -e
  if grep -q "button tapped" touch-script-out.out; then
    echo "FAIL: outside tap reached button"; exit 1
  fi
  echo "outside tap correctly produced no button action"
else
  echo "== host is not arm64: native execute skipped here, CI arm64 runs it"
fi
echo "ALL TESTS PASS"
