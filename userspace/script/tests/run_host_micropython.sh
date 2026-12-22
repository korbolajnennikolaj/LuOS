#!/bin/sh
# SPDX-License-Identifier: MIT
set -eu
cd "$(dirname "$0")"
make -C ../micropython
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT HUP INT TERM
# Resolve target-libc calendar and floating-point helpers at the host ABI.
objcopy --redefine-sym gmtime_r=host_gmtime_r --redefine-sym mktime=host_mktime \
  --redefine-sym isfinite=host_isfinite --redefine-sym isinf=host_isinf \
  --redefine-sym isnan=host_isnan --redefine-sym signbit=host_signbit \
  ../micropython/build/firmware.o "$out/firmware.o"
cc -Wall -Wextra -Werror -no-pie -I../../../src/components/RMI -idirafter ../../rmi/libc/include -I../micropython \
  host_micropython.c "$out/firmware.o" -lm -o "$out/mp-test"
"$out/mp-test" multiprocessing_contract.py
cp stdlib_contract.py "$out"
(cd "$out" && ./mp-test stdlib_contract.py)
