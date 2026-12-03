#!/bin/sh
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

set -e
cd "$(dirname "$0")/../../.."
GCCINC=$(gcc -print-file-name=include)
CFLAGS="-m64 -ffreestanding -O2 -w -nostdlib -nostdinc -fno-builtin -fno-stack-protector -fno-pie -fno-pic -mno-red-zone -mcmodel=kernel -msse -msse2 -mno-mmx -I./include -I./src -I./lib -I$GCCINC -I./src/lua/include -I./src/lua/core -I./src/lua -I./micropython/ports/luos -I./linux/kpi -I./linux/gen -fsyntax-only"
for f in src/drivers/GPU/gpu_demo_gl.c src/drivers/GPU/gpu_demo_vk.c src/drivers/GPU/gfx_lib.c src/drivers/GPU/gpu_core.c src/drivers/GPU/mesa_translator.c; do
    gcc $CFLAGS "$f"
done
echo "gpu build: 5 components compile, PASS"
