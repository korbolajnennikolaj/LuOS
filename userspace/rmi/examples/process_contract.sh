#!/bin/sh
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj
set -eu
cd "$(dirname "$0")"
make -C ../libc
"${CC:-gcc}" -m64 -ffreestanding -fno-builtin -fno-stack-protector -fno-pie -fno-pic \
    -msse -msse2 -mno-mmx -mno-80387 -mno-red-zone -mcmodel=small -O2 -Wall -Wextra \
    -I../libc/include -I../../../src/components/RMI -I../libc \
    -static -nostdlib -Wl,-Ttext-segment=0x400000 -Wl,--build-id=none \
    -o process_contract process_contract.c ../libc/librmi.a
