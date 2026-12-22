#!/bin/sh
# SPDX-License-Identifier: MIT
set -eu
dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$dir/../../../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$root"
build() {
    "${CC:-cc}" -std=gnu11 -O1 -g -Wall -Wextra -Werror -pthread ${TEST_CFLAGS:-} \
        -I"$dir" -Isrc/components/RMI -Iuserspace/rmi/libc "$@"
}
build -Iuserspace/rmi/libc/include -DRMI_HAVE_LIBC -include "$dir/transport.h" -c userspace/rmi/libc/rmi_user.c -o "$tmp/lib.o"
build -include "$dir/transport.h" -c "$dir/state_size.c" -o "$tmp/state.o"
build -Iuserspace/rmi/libc/include -ffunction-sections -fdata-sections -fno-builtin \
    -include "$dir/transport.h" -c userspace/rmi/libc/rmi_libc.c -o "$tmp/runtime.o"
# Namespace the freestanding libc's definitions so the test harness and
# the mocked transport continue to use the host C library.
"${NM:-nm}" -g --defined-only "$tmp/runtime.o" | awk 'NF == 3 { print $3, "guest_" $3 }' > "$tmp/symbols"
"${OBJCOPY:-objcopy}" --redefine-syms="$tmp/symbols" "$tmp/runtime.o"
build -Iuserspace/rmi/libc/include -ffunction-sections -fdata-sections -fno-builtin \
    -include "$dir/transport.h" -c "$dir/thread_impl.c" -o "$tmp/thread.o"
"${NM:-nm}" -g --defined-only "$tmp/thread.o" | awk 'NF == 3 { print $3, "guest_" $3 }' > "$tmp/symbols"
"${OBJCOPY:-objcopy}" --redefine-syms="$tmp/symbols" "$tmp/thread.o"
build "$dir/test.c" "$tmp/lib.o" "$tmp/state.o" "$tmp/runtime.o" "$tmp/thread.o" \
    -Wl,--gc-sections -o "$tmp/test"
"$tmp/test"
