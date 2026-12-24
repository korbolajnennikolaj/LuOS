# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

CC ?= gcc
CFLAGS = -m64 -ffreestanding -fno-builtin -fno-stack-protector -fno-pie -fno-pic \
         -msse -msse2 -mno-mmx -mno-80387 -mno-red-zone -mcmodel=small \
         -fno-asynchronous-unwind-tables -fno-unwind-tables -O2 -Wall -Wextra \
         -I../libc/include -I../../../src/components/RMI -I../libc
LDFLAGS = -static -nostdlib -Wl,-Ttext-segment=0x400000 -Wl,--build-id=none

GPU_NATIVE_TESTS=egl_standard_test gl_standard_test gpu_surface_ownership_test gpu_route_test \
                 vk_surface_draw_indexed vk_surface_draw_indexed_variants vk_surface_draw_indexed_standard \
                 vk_physical_query_test vk_device_resources_test vk_transfer_contract \
                 vk_descriptor_test vk_uniform_draw_test vk_sync_test
GPU_VK_TESTS=$(filter vk_%,$(GPU_NATIVE_TESTS))
GPU_VK_HEADERS=$(wildcard ../libc/include/vulkan/*.h ../libc/include/vk_video/*.h ../libc/include/rmi/vk_*.h ../tests/vk_spirv/*.h)
GPU_NATIVE_HEADERS=$(shell $(CC) -print-file-name=include)
GPU_SURFACES=gl_surface_triangle vk_surface vk_surface_draw vk_surface_ir
all: hello gpu_clear mp_demo $(GPU_SURFACES)

gpu-tests: $(GPU_NATIVE_TESTS)

hello: hello.c ../libc/librmi.a
	$(CC) $(CFLAGS) -o $@ hello.c ../libc/librmi.a $(LDFLAGS)

gpu_clear: gpu_clear.c ../libc/librmi.a
	$(CC) $(CFLAGS) -o $@ gpu_clear.c ../libc/librmi.a $(LDFLAGS)

mp_demo: mp_demo.c ../libc/librmi.a ../libc/include/rmi/process.h ../libc/include/rmi/scheduler.h
	$(CC) $(CFLAGS) -o $@ mp_demo.c ../libc/librmi.a $(LDFLAGS)

gl_surface_triangle: gl_surface_triangle.c ../libc/librmi.a ../libc/include/rmi/gl_surface.h
	$(CC) $(CFLAGS) -o $@ $< ../libc/librmi.a $(LDFLAGS)

$(GPU_NATIVE_TESTS): CFLAGS += -nostdinc -isystem $(GPU_NATIVE_HEADERS) -DVK_NO_PROTOTYPES
$(GPU_VK_TESTS): $(GPU_VK_HEADERS)
$(GPU_NATIVE_TESTS): %: %.c ../libc/librmi.a
	$(CC) $(CFLAGS) -o $@ $< ../libc/librmi.a $(LDFLAGS)

vk_surface_draw_indexed vk_surface_draw_indexed_variants: ../tests/vk_spirv/material.h ../libc/include/rmi/vk_surface_draw.h ../libc/include/rmi/vk_surface_shader.h
egl_standard_test: ../libc/include/rmi/egl_standard.h
gpu_route_test: ../libc/include/rmi/media_route.h
gl_standard_test: ../libc/include/rmi/gl_standard_generated.h

vk_surface vk_surface_draw vk_surface_ir: %: %.c ../libc/librmi.a
	$(CC) $(CFLAGS) -o $@ $< ../libc/librmi.a $(LDFLAGS)

scanout_triangle: scanout_triangle.c ../libc/librmi.a
	$(CC) $(CFLAGS) -o $@ $< ../libc/librmi.a $(LDFLAGS)

# Opt-in ring-3 regression; run the result inside LuOS, not on the host.
event_contract: event_contract.c ../libc/librmi.a
	$(CC) $(CFLAGS) -o $@ event_contract.c ../libc/librmi.a $(LDFLAGS)

stream_wc: stream_wc.c ../libc/librmi.a ../libc/include/rmi/stream.h
	$(CC) $(CFLAGS) -o $@ stream_wc.c ../libc/librmi.a $(LDFLAGS)

stream_bench: stream_bench.c ../libc/librmi.a ../libc/include/rmi/stream.h
	$(CC) $(CFLAGS) -o $@ stream_bench.c ../libc/librmi.a $(LDFLAGS)

shared_stream: shared_stream.c ../libc/librmi.a ../libc/include/rmi/stream.h ../libc/include/rmi/shared.h
	$(CC) $(CFLAGS) -o $@ shared_stream.c ../libc/librmi.a $(LDFLAGS)

shared_contract: shared_contract.c ../libc/librmi.a ../libc/include/rmi/shared.h
	$(CC) $(CFLAGS) -o $@ shared_contract.c ../libc/librmi.a $(LDFLAGS)

thread_contract: thread_contract.c ../libc/include/pthread.h ../libc/librmi.a
	$(CC) $(CFLAGS) -o $@ $< ../libc/librmi.a $(LDFLAGS)

cpp_thread_contract: cpp_thread_contract.cpp ../libc/include/rmi/thread.hpp ../libc/include/rmi/thread.h ../libc/librmi.a
	$(CXX) $(CFLAGS) -std=c++11 -fno-exceptions -fno-rtti -o $@ $< ../libc/librmi.a $(LDFLAGS)

clean:
	rm -f $(GPU_NATIVE_TESTS) hello gpu_clear scanout_triangle $(GPU_SURFACES) mp_demo event_contract stream_wc stream_bench shared_stream shared_contract cpp_thread_contract thread_contract

.PHONY: all gpu-tests clean
