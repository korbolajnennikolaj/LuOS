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

OBJS += rmi_fs_metadata.o
OBJS += rmi_fs_io.o
OBJS += rmi_loopdatagram.o
OBJS += rmi_sync_ext.o
OBJS += rmi_entropy.o rmi_misc.o rmi_setjmp.o
OBJS += rmi_vm_posix.o
OBJS += rmi_typed_io.o
OBJS += rmi_vk_window.o
OBJS += rmi_clock.o rmi_vk_graph.o rmi_thread.o rmi_gl_standard.o rmi_egl_standard.o


MUSL_MATH_OBJS := $(patsubst %.c,%.o,$(wildcard musl_math/*.c))
OBJS += $(MUSL_MATH_OBJS)
OBJS += rmi_printf_fp.o rmi_stdio_compat.o $(patsubst %.c,%.o,$(wildcard musl_scan/*.c))

all: librmi.a

rmi_thread.o rmi_user.o rmi_libc.o: rmi_thread_state.h
rmi_thread.o: include/pthread.h include/rmi/thread.h

librmi.a: $(OBJS)
	$(AR) rcs $@ $^

%.o: %.c rmi_sys.h rmi_libc.h include/rmi/process.h include/rmi/scheduler.h include/rmi/stream.h include/rmi/gpu_upload.h \
        ../../../src/components/RMI/rmi.h ../../../src/components/RMI/rmi_proto.h
	$(CC) $(CFLAGS) -c $< -o $@

rmi_vk_window.o: include/rmi/vk_window_memory.inc include/rmi/vk_window_profile.h include/rmi/vk_window.h include/rmi/vk_wsi.h include/rmi/vk_images.h include/rmi/vk_transfer_standard.h include/rmi/vk_transfer_images.inc include/rmi/media_route.h include/rmi/vk_mixed.h include/rmi/vk_mixed_wire.h include/rmi/vk_bounded_wire.h include/rmi/vk_bounded_shader.h include/rmi/vk_profile_pipeline_wire.h include/rmi/vk_profile_pipeline.h include/rmi/vk_transfer_graphics.inc include/rmi/vk_dynamic.h
rmi_vk_graph.o: include/rmi/vk_graph.h include/rmi/vk_graph_wire.h include/rmi/vk_graph_schema.h include/rmi/vk_graph_call.h

clean:
	rm -f $(OBJS) librmi.a

.PHONY: all clean

rmi_gl_standard.o: include/rmi/gl_standard.h include/rmi/gl_standard_generated.h include/rmi/gl_surface.h rmi_thread_state.h

rmi_egl_standard.o: include/rmi/egl_standard.h include/rmi/gl_standard.h include/rmi/gl_standard_generated.h rmi_thread_state.h

rmi_clock.o: include/time.h include/sys/time.h

rmi_libc.o: rmi_printf_fp.h
rmi_printf_fp.o: rmi_printf_fp.c rmi_printf_fp.h
	$(CC) $(CFLAGS) -m80387 -c $< -o $@

# Numeric conversion uses x87 for the x86-64 ABI's 80-bit long double.
musl_scan/%.o: musl_scan/%.c musl_scan/shgetc.h include/stdio.h
	$(CC) $(CFLAGS) -m80387 -Imusl_math -Dhidden='__attribute__((visibility("hidden")))' -c $< -o $@

# Pure arithmetic only; compile against the native SDK and vendor internal headers.
musl_math/%.o: musl_math/%.c $(wildcard musl_math/*.h)
	$(CC) $(CFLAGS) -Imusl_math -Dhidden='__attribute__((visibility("hidden")))' -c $< -o $@

rmi_fs_metadata.o: include/sys/stat.h include/dirent.h

rmi_sync_ext.o: include/pthread.h include/semaphore.h include/time.h

rmi_loopdatagram.o: include/rmi/loopdatagram.h

rmi_setjmp.o: rmi_setjmp.S
	$(CC) $(CFLAGS) -c $< -o $@

rmi_vm_posix.o: include/sys/mman.h include/sys/utsname.h

rmi_typed_io.o: include/sys/uio.h include/sys/ioctl.h include/poll.h
