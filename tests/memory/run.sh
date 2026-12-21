#!/bin/sh
# SPDX-License-Identifier: MIT
# Run from any directory on an x86-64 Unix host with a GNU C compiler.
set -eu
cd "$(dirname "$0")/../.."
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
for test in ${*:-heap pmm vmm}; do
    case "$test" in heap|pmm|vmm) ;; *) exit 2 ;; esac
    ${CC:-cc} -std=gnu11 -O2 -Wall -Wextra -Werror -Iinclude -Isrc \
        -ffunction-sections -fdata-sections -Wl,--gc-sections \
        "tests/memory/$test.c" -o "$d/$test"
    "$d/$test"
    if [ "$test" = vmm ]; then "$d/$test" fragments; fi
    printf 'PASS %s\n' "$test"
done
