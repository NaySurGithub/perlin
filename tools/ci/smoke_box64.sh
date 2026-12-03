#!/bin/sh
# Real CPU-translation test on an ARM64 runner; no Mojang binaries required.
set -eu
runtime=$(cd "$1" && pwd)
root=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
test -x "$runtime/box64"
test -s "$runtime/licenses/Box64-LICENSE.txt"
test -s "$runtime/licenses/guest-packages.txt"
test -s "$runtime/guest-libs/libstdc++.so.6"
test -s "$runtime/guest-libs/libgcc_s.so.1"
LC_ALL=C readelf -h "$runtime/box64" | grep -q 'AArch64'
"$runtime/box64" -v
x86_64-linux-gnu-g++ -std=c++17 -O2 -pthread "$root/tests/box64_guest_smoke.cpp" -o "$work/guest"
LC_ALL=C readelf -h "$work/guest" | grep -q 'Advanced Micro Devices X86-64'
mkdir -p "$work/cache"
# Same guest library and recompiler settings as the launcher. Repeat to cover
# a second startup using the same cache; timeout protects the CI runner.
for run in 1 2; do
    env BOX64_LD_LIBRARY_PATH="$runtime/guest-libs" BOX64_NORCFILES=1 BOX64_DYNAREC=1 \
        BOX64_DYNAREC_STRONGMEM=2 BOX64_DYNACACHE=1 BOX64_DYNACACHE_FOLDER="$work/cache" \
        BOX64_DYNACACHE_LIMIT=512 timeout 120 "$runtime/box64" "$work/guest" > "$work/log" 2>&1 || {
            cat "$work/log"; exit 1;
        }
    cat "$work/log"
    grep -q 'Perlin Box64 guest smoke: ok' "$work/log"
done
