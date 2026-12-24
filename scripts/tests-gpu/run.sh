#!/bin/sh
# SPDX-License-Identifier: MIT
# Compile actual kernel source in userspace and discard unrelated hardware
# functions. Assertions stay enabled even when an outer build uses NDEBUG.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT HUP INT TERM
CC=${CC:-cc}
for test in test_mesa_client test_scanout; do
    "$CC" -std=gnu11 -O2 -UNDEBUG -ffunction-sections -fdata-sections \
        -I"$ROOT/src" -idirafter "$ROOT/include" -idirafter "$ROOT/lib" \
        -Wl,--gc-sections "$ROOT/scripts/tests-gpu/$test.c" -o "$TMP/$test"
    "$TMP/$test"
done
