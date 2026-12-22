#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
for t in scanout_wire scanout_kms scanout_render; do
    ${CC:-cc} -O2 '-DMAX(a,b)=((a)>(b)?(a):(b))' -ffunction-sections -fdata-sections -Isrc -iquote include -iquote lib \
        "tests/host/$t.c" -Wl,--gc-sections -o "$d/$t"
    "$d/$t"
done
