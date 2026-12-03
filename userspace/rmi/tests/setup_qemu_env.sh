#!/bin/sh
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

set -e
TOOLS=${1:-/home/z/my-project/work/tools}
mkdir -p "$TOOLS/debs" "$TOOLS/sysroot"
cd "$TOOLS/debs"
apt-get download qemu-system-x86 qemu-system-common qemu-system-data seabios ipxe-qemu nasm xorriso mtools \
    libaio1t64 libcapstone5 libfdt1 libfuse3-4 libibverbs1 libpmem1 librdmacm1t64 libslirp0 liburing2 \
    libvdeplug2t64 libndctl6 libdaxctl1 libnl-3-200 libnl-route-3-200 libkmod2 \
    libisoburn1t64 libisofs6t64 libburn4t64 libjte2 libreadline8t64
for d in *.deb; do dpkg -x "$d" "$TOOLS/sysroot"; done
cp "$TOOLS/sysroot/usr/share/seabios/"*.bin "$TOOLS/sysroot/usr/share/qemu/" 2>/dev/null || true

cd "$TOOLS"
curl -fsSL -o limine-binary.tar.gz https://github.com/Limine-Bootloader/Limine/releases/download/v12.11.3/limine-binary.tar.gz
curl -fsSL -o limine-src.tar.gz https://github.com/Limine-Bootloader/Limine/releases/download/v12.11.3/limine-12.11.3.tar.gz
rm -rf limine-12.11.3
tar -xzf limine-src.tar.gz
cd limine-12.11.3
PATH="$TOOLS/sysroot/usr/bin:$PATH" LD_LIBRARY_PATH="$TOOLS/sysroot/usr/lib/x86_64-linux-gnu:$TOOLS/sysroot/usr/lib" \
    ./configure --enable-bios --enable-bios-cd --enable-uefi-x86-64 --enable-uefi-cd \
    CC_FOR_TARGET=gcc LD_FOR_TARGET=ld OBJCOPY_FOR_TARGET=objcopy OBJDUMP_FOR_TARGET=objdump READELF_FOR_TARGET=readelf
PATH="$TOOLS/sysroot/usr/bin:$PATH" LD_LIBRARY_PATH="$TOOLS/sysroot/usr/lib/x86_64-linux-gnu:$TOOLS/sysroot/usr/lib" \
    make -j"$(nproc)"
mkdir -p "$TOOLS/limine-install/bin" "$TOOLS/limine-install/share/limine"
cp bin/limine "$TOOLS/limine-install/bin/"
cp bin/limine-bios.sys bin/limine-bios-cd.bin bin/limine-uefi-cd.bin "$TOOLS/limine-install/share/limine/"
echo "QEMU tools ready: $TOOLS"
