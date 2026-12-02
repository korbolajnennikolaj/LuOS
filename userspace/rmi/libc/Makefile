# SPDX-License-Identifier: MIT
# librmi.a — root RMI library for freestanding C/C++ servants (ring 3).
#
# The library is built with the host GCC but without any libc: the
# kernel-side header src/components/RMI/rmi.h is shared verbatim, so a
# servant program uses exactly the same rmi_* API as kernel code, and
# the transport is the RMI doorbell syscall (rmi_sys.h) instead of a
# direct call. SSE2 is allowed because rmi_value_t carries doubles and
# the kernel runs Lua with SSE enabled as well.

CC      ?= gcc
AR      ?= ar
CFLAGS  = -m64 -ffreestanding -fno-builtin -fno-stack-protector -fno-pie -fno-pic \
          -msse -msse2 -mno-mmx -mno-80387 -mno-red-zone -mcmodel=small \
          -fno-asynchronous-unwind-tables -fno-unwind-tables \
          -O2 -Wall -Wextra -I../../../src/components/RMI -I.

OBJS = rmi_user.o rmi_start.o

all: librmi.a

librmi.a: $(OBJS)
	$(AR) rcs $@ $^

%.o: %.c rmi_sys.h ../../../src/components/RMI/rmi.h ../../../src/components/RMI/rmi_proto.h
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) librmi.a

.PHONY: all clean
