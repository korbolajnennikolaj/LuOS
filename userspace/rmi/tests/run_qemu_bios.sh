#!/bin/sh
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

set -e
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
TOOLS=${LUOS_TOOLS:-/home/z/my-project/work/tools}
export PATH="$TOOLS/limine-install/bin:$TOOLS/sysroot/usr/bin:$PATH"
export LD_LIBRARY_PATH="$TOOLS/sysroot/usr/lib/x86_64-linux-gnu:$TOOLS/sysroot/usr/lib"
export LIMINE_PATH="$TOOLS/limine-install/share/limine"
[ -f /tmp/empty-firmware.zip ] || python3 -c "import zipfile; zipfile.ZipFile('/tmp/empty-firmware.zip','w').writestr('README','no firmware\n')"
make -C "$ROOT" iso-limine INITFS=none LIMINE_PATH="$LIMINE_PATH" GPU_FIRMWARE_ZIP=/tmp/empty-firmware.zip
qemu-system-x86_64 -L "$TOOLS/sysroot/usr/share/qemu" -cdrom "$ROOT/LuOS_limine.iso" \
    -m 1024 -boot d -vga std -display none -vnc :0 \
    -serial file:/tmp/luos-serial.log -monitor unix:/tmp/luos-qemu.sock,server,nowait
