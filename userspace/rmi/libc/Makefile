# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj
# librmi.a — root RMI library for freestanding C/C++ servants (ring 3).
#
# The library is built with the host GCC but without any libc: the
# kernel-side header src/components/RMI/rmi.h is shared verbatim, so a
# servant program uses exactly the same rmi_* API as kernel code, and
# the transport is the RMI doorbell syscall (rmi_sys.h) instead of a
# direct call. The bundled standard headers implement the C library on
# top of RMI spaces (console, fs, time, process, scheduler). rmi/process.h
# and rmi/scheduler.h wrap the kernel process and scheduler spaces.

CC      ?= gcc
AR      ?= ar
CFLAGS  = -m64 -ffreestanding -fno-builtin -fno-stack-protector -fno-pie -fno-pic \
          -msse -msse2 -mno-mmx -mno-80387 -mno-red-zone -mcmodel=small \
          -fno-asynchronous-unwind-tables -fno-unwind-tables \
          -DRMI_HAVE_LIBC -O2 -Wall -Wextra -Iinclude -I../../../src/components/RMI -I.

OBJS = rmi_user.o rmi_start.o rmi_libc.o rmi_math.o rmi_ctype.o rmi_process.o rmi_scheduler.o rmi_stream.o rmi_gpu_upload.o

OBJS += rmi_vk_graph.o rmi_thread.o rmi_gl_standard.o rmi_egl_standard.o


all: librmi.a

rmi_thread.o rmi_user.o rmi_libc.o: rmi_thread_state.h
rmi_thread.o: include/pthread.h include/rmi/thread.h

librmi.a: $(OBJS)
	$(AR) rcs $@ $^

%.o: %.c rmi_sys.h rmi_libc.h include/rmi/process.h include/rmi/scheduler.h include/rmi/stream.h include/rmi/gpu_upload.h \
        ../../../src/components/RMI/rmi.h ../../../src/components/RMI/rmi_proto.h
	$(CC) $(CFLAGS) -c $< -o $@

rmi_vk_graph.o: include/rmi/vk_graph.h include/rmi/vk_graph_wire.h include/rmi/vk_graph_schema.h include/rmi/vk_graph_call.h

clean:
	rm -f $(OBJS) librmi.a

.PHONY: all clean

rmi_gl_standard.o: include/rmi/gl_standard.h include/rmi/gl_standard_generated.h include/rmi/gl_surface.h rmi_thread_state.h

rmi_egl_standard.o: include/rmi/egl_standard.h include/rmi/gl_standard.h include/rmi/gl_standard_generated.h rmi_thread_state.h
