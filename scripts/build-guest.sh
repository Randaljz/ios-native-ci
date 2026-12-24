#!/bin/sh
# Compile a guest C/ObjC file into an arm64 Mach-O executable with
# clang+lld. No Apple SDK, headers, or libraries: the guest is
# freestanding and imports are left undefined for ina-loader to bind.
# Chained fixups are ON (the modern default) so the loader's chain
# walker is exercised by every guest.
set -eu
src=$1; out=$2
clang -target arm64-apple-ios17.0 -O2 -fno-stack-protector \
      -fno-builtin -c "$src" -o "$out.o"
lld -flavor darwin -arch arm64 -platform_version ios 17.0 17.0 \
    -undefined dynamic_lookup -fixup_chains -e _main \
    -o "$out" "$out.o"
