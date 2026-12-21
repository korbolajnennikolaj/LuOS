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
        -I"$dir" -Isrc/components/RMI -idirafter userspace/rmi/libc/include "$@"
}
build -c src/components/RMI/rmi_stream.c -o "$tmp/kernel.o"
build -include "$dir/transport.h" -c userspace/rmi/libc/rmi_stream.c -o "$tmp/lib.o"
build -include "$dir/transport.h" -include fcntl.h -Iuserspace/rmi/libc \
    -Dmain=stream_wc_main -c userspace/rmi/examples/stream_wc.c -o "$tmp/wc.o"
build -include "$dir/transport.h" -Iuserspace/rmi/libc -Dmain=shared_stream_main \
    -c userspace/rmi/examples/shared_stream.c -o "$tmp/shared.o"
build "$dir/test.c" "$tmp/kernel.o" "$tmp/lib.o" "$tmp/wc.o" "$tmp/shared.o" -o "$tmp/test"
"$tmp/test"
"$tmp/test" --shared
: > "$tmp/empty"
test "$("$tmp/test" "$tmp/empty")" = '0 bytes, 0 newlines'
python3 -c 'import sys; sys.stdout.buffer.write(bytes(range(256))*1025)' > "$tmp/binary"
test "$("$tmp/test" "$tmp/binary")" = '262400 bytes, 1025 newlines'
echo 'PASS: stream_wc FILE entry point (empty + binary), host adapters'
