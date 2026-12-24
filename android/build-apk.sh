#!/bin/sh
# Build the sideloadable debug APK without Gradle/AGP: the repo is a
# plain C + Makefile project, so packaging uses the SDK build-tools
# directly (aapt2 + javac + d8 + zipalign + apksigner). No downloads
# beyond the SDK/NDK the host already has, nothing Apple anywhere.
#
# Layout inside the APK:
#   lib/arm64-v8a/libina_loader.so  loader+runtime, native arm64 PIE
#                                   executable (extracted by Android to
#                                   nativeLibraryDir, which stays
#                                   executable under W^X)
#   assets/guest-wave2              own UIKit demo Mach-O (frame.png)
#   assets/guest-hello              own hello Mach-O
#   classes.dex                     MainActivity glue only
#
# Env: ANDROID_HOME/ANDROID_SDK_ROOT, JAVA_HOME, ANDROID_NDK_HOME or
# NDK_HOME (auto-detected under $ANDROID_HOME/ndk/* when unset).
# Needs clang+lld on PATH for the guest demos (scripts/build-guest.sh).
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
ANDROID_DIR="$ROOT/android"
OUT_DIR="$ANDROID_DIR/build"
APK="$OUT_DIR/ina-debug.apk"
MIN_SDK=28
TARGET_SDK=34
ABI=arm64-v8a

SDK=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}
[ -n "$SDK" ] || SDK="$HOME/toolchain/android-sdk"
[ -d "$SDK" ] || { echo "Android SDK tidak ditemukan: $SDK (set ANDROID_HOME)" >&2; exit 1; }

JAVA_HOME=${JAVA_HOME:-}
if [ -z "$JAVA_HOME" ] && [ -d "$HOME/toolchain/jdk17" ]; then
    JAVA_HOME="$HOME/toolchain/jdk17"
fi
[ -n "$JAVA_HOME" ] && PATH="$JAVA_HOME/bin:$PATH"
command -v javac >/dev/null || { echo "javac tidak ada (set JAVA_HOME)" >&2; exit 1; }
command -v clang >/dev/null && command -v lld >/dev/null || {
    echo "clang+lld dibutuhkan untuk guest demo" >&2; exit 1; }

NDK=${ANDROID_NDK_HOME:-${NDK_HOME:-}}
if [ -z "$NDK" ]; then
    for d in "$SDK"/ndk/* "$HOME"/toolchain/android-ndk-*; do
        [ -d "$d/toolchains/llvm" ] && NDK=$d && break
    done
fi
[ -n "$NDK" ] && [ -d "$NDK" ] || {
    echo "NDK tidak ditemukan (set ANDROID_NDK_HOME)" >&2; exit 1; }
NDK_BIN="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
CC="$NDK_BIN/aarch64-linux-android${MIN_SDK}-clang"
[ -x "$CC" ] || { echo "NDK clang tidak ada: $CC" >&2; exit 1; }

BUILD_TOOLS=$(ls -d "$SDK"/build-tools/* | sort -V | tail -1)
PLATFORM=$(ls -d "$SDK"/platforms/android-* | sort -V | tail -1)
ANDROID_JAR="$PLATFORM/android.jar"
echo "SDK=$SDK"
echo "NDK=$NDK"
echo "build-tools=$BUILD_TOOLS platform=$PLATFORM"

rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR/lib/$ABI" "$OUT_DIR/assets" "$OUT_DIR/classes" "$OUT_DIR/res-compiled"

# --- native loader+runtime: same source list as the Makefile target,
# parsed from it so new runtime files join the APK automatically.
SRCS=$(sed -n '/^ina-loader:/,/^guest\/hello:/p' "$ROOT/Makefile" \
    | tr '\\' ' ' | tr ' ' '\n' | grep '^src/.*\.c$' | sort -u)
[ -n "$SRCS" ] || { echo "daftar src/*.c tidak terbaca dari Makefile" >&2; exit 1; }
echo "native sources: $(echo "$SRCS" | wc -l) file"
# shellcheck disable=SC2086
"$CC" -O2 -Wall -Wextra -fPIE -pie \
    -o "$OUT_DIR/lib/$ABI/libina_loader.so" \
    $(for s in $SRCS; do echo "$ROOT/$s"; done) -lm -ldl
if [ -z "${INA_NO_STRIP:-}" ]; then
    "$NDK_BIN/llvm-strip" --strip-unneeded "$OUT_DIR/lib/$ABI/libina_loader.so"
fi

# --- guest demos (own Mach-O, built exactly like CI guests)
"$ROOT/scripts/build-guest.sh" "$ROOT/guest/hello.c" "$OUT_DIR/assets/guest-hello"
"$ROOT/scripts/build-guest.sh" "$ROOT/guest/wave2.m" "$OUT_DIR/assets/guest-wave2"
rm -f "$OUT_DIR/assets/guest-hello.o" "$OUT_DIR/assets/guest-wave2.o"

# --- bundled free fonts (Inter + Noto Emoji, OFL-1.1; see assets/fonts)
mkdir -p "$OUT_DIR/assets/fonts"
cp "$ROOT/assets/fonts/Inter-Regular.ttf" "$ROOT/assets/fonts/Inter-SemiBold.ttf" \
   "$ROOT/assets/fonts/NotoEmoji-Regular.ttf" "$ROOT/assets/fonts/OFL-Inter.txt" \
   "$ROOT/assets/fonts/OFL-NotoEmoji.txt" "$OUT_DIR/assets/fonts/"
echo "bundled fonts: $(du -sh "$OUT_DIR/assets/fonts" | cut -f1)"

# --- optional bundled Feather (official IPA, supplied at build time,
# never committed): FEATHER_IPA=/path/Feather.ipa sh android/build-apk.sh
if [ -n "${FEATHER_IPA:-}" ]; then
    [ -f "$FEATHER_IPA" ] || { echo "FEATHER_IPA tidak ditemukan: $FEATHER_IPA" >&2; exit 1; }
    cp "$FEATHER_IPA" "$OUT_DIR/assets/feather.ipa"
    echo "bundled feather.ipa: $(wc -c < "$OUT_DIR/assets/feather.ipa") B"
    sha256sum "$OUT_DIR/assets/feather.ipa"
fi

# --- Java glue -> dex
# -classpath (not -bootclasspath): android.jar has no LambdaMetafactory,
# and d8/min-api 28 handles the invokedynamic lambdas natively.
javac -encoding UTF-8 -source 8 -target 8 -nowarn -classpath "$ANDROID_JAR" \
    -d "$OUT_DIR/classes" \
    "$ANDROID_DIR/java/dev/ina/iosnative/MainActivity.java" \
    "$ANDROID_DIR/java/dev/ina/iosnative/QueueClient.java"
"$BUILD_TOOLS/d8" --lib "$ANDROID_JAR" --min-api "$MIN_SDK" \
    --output "$OUT_DIR" "$OUT_DIR"/classes/dev/ina/iosnative/*.class

# --- resources + manifest + assets -> unsigned APK
"$BUILD_TOOLS/aapt2" compile --dir "$ANDROID_DIR/res" -o "$OUT_DIR/res-compiled"
"$BUILD_TOOLS/aapt2" link \
    -I "$ANDROID_JAR" \
    --manifest "$ANDROID_DIR/AndroidManifest.xml" \
    -A "$OUT_DIR/assets" \
    --min-sdk-version "$MIN_SDK" --target-sdk-version "$TARGET_SDK" \
    -o "$OUT_DIR/unsigned.apk" "$OUT_DIR"/res-compiled/*.flat

# --- add dex + native lib (stored, page-aligned for mmap/exec)
(cd "$OUT_DIR" && zip -q unsigned.apk classes.dex \
    && zip -q -0 unsigned.apk "lib/$ABI/libina_loader.so")
"$BUILD_TOOLS/zipalign" -f -p 4 "$OUT_DIR/unsigned.apk" "$OUT_DIR/aligned.apk"

# --- debug signing (standard local debug key; never committed)
KEYSTORE="$HOME/.android/debug.keystore"
if [ ! -f "$KEYSTORE" ]; then
    mkdir -p "$HOME/.android"
    keytool -genkeypair -keystore "$KEYSTORE" -storepass android \
        -keypass android -alias androiddebugkey -keyalg RSA -keysize 2048 \
        -validity 10000 -dname "CN=Android Debug,O=Android,C=US" >/dev/null 2>&1
fi
"$BUILD_TOOLS/apksigner" sign --ks "$KEYSTORE" --ks-pass pass:android \
    --key-pass pass:android --out "$APK" "$OUT_DIR/aligned.apk"
"$BUILD_TOOLS/apksigner" verify "$APK"

echo "=== APK ==="
"$BUILD_TOOLS/aapt2" dump badging "$APK" | grep -E "^package:|^sdkVersion:|^targetSdkVersion:|^native-code:|^launchable-activity:"
ls -l "$APK" "$OUT_DIR/lib/$ABI/libina_loader.so"
sha256sum "$APK"
unzip -l "$APK"
