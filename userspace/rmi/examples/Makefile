# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

CC ?= gcc
CFLAGS = -m64 -ffreestanding -fno-builtin -fno-stack-protector -fno-pie -fno-pic \
         -msse -msse2 -mno-mmx -mno-80387 -mno-red-zone -mcmodel=small \
         -fno-asynchronous-unwind-tables -fno-unwind-tables -O2 -Wall -Wextra \
         -I../libc/include -I../../../src/components/RMI -I../libc
LDFLAGS = -static -nostdlib -Wl,-Ttext-segment=0x400000 -Wl,--build-id=none

all: hello gpu_clear mp_demo script_servant

hello: hello.c ../libc/librmi.a
	$(CC) $(CFLAGS) -o $@ hello.c ../libc/librmi.a $(LDFLAGS)

gpu_clear: gpu_clear.c ../libc/librmi.a
	$(CC) $(CFLAGS) -o $@ gpu_clear.c ../libc/librmi.a $(LDFLAGS)

mp_demo: mp_demo.c ../libc/librmi.a ../libc/include/rmi/process.h ../libc/include/rmi/scheduler.h
	$(CC) $(CFLAGS) -o $@ mp_demo.c ../libc/librmi.a $(LDFLAGS)

# The process that hosts the Lua and Python implementations of RMI spaces
# (the kernel runs the interpreter in it): no C library, only the doorbell.
script_servant: script_servant.c ../libc/librmi.a ../libc/rmi_sys.h ../../../src/components/RMI/rmi_proto.h
	$(CC) $(CFLAGS) -o $@ script_servant.c ../libc/librmi.a $(LDFLAGS)

clean:
	rm -f hello gpu_clear mp_demo script_servant

.PHONY: all clean
