# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

CC ?= gcc
CXX ?= g++
READELF ?= readelf
LIBC = ../libc
RMI = ../../../src/components/RMI
FLAGS = -m64 -O2 -Wall -Wextra -fno-pie -fno-stack-protector -ffunction-sections -fdata-sections
LIBSTDCPP = $(shell $(CXX) -print-file-name=libstdc++.a)
LIBGCC = $(shell $(CXX) -print-libgcc-file-name)
LIBGCC_EH = $(shell $(CXX) -print-file-name=libgcc_eh.a)

all: std_thread_contract

gnu_start.o: gnu_start.c $(LIBC)/rmi_sys.h
	$(CC) $(FLAGS) -ffreestanding -fno-pic -I$(LIBC) -I$(RMI) -c $< -o $@

std_thread_contract.o: std_thread_contract.cpp
	$(CXX) $(FLAGS) -std=c++17 -c $< -o $@

std_thread_contract: std_thread_contract.o gnu_start.o $(LIBC)/librmi.a
	$(CXX) -nostdlib -static -no-pie -Wl,--gc-sections,--eh-frame-hdr,--build-id=none -o $@ $^ \
	    -Wl,--start-group $(LIBSTDCPP) $(LIBGCC) $(LIBGCC_EH) $(LIBC)/librmi.a -Wl,--end-group
	@if $(READELF) -l $@ | grep -Eq '^[[:space:]]+INTERP[[:space:]]'; then \
	    echo "Unsupported ELF interpreter in native C++ executable" >&2; exit 1; fi

clean:
	rm -f gnu_start.o std_thread_contract.o std_thread_contract

.PHONY: all clean

# GNU C++ classic locale uses the matching toolchain's public x86-64
# locale/FILE declarations; implementation and all I/O are native RMI.
CLASSIC_OBJS = classic/locale.o classic/wide.o classic/iconv.o classic/extras.o classic/swformat.o
all: libgnurmi.a
libgnurmi.a: $(CLASSIC_OBJS)
	$(AR) rcs $@ $^
classic/%.o: classic/%.c classic/langinfo.inc
	$(CC) $(FLAGS) -mno-red-zone -ftls-model=local-exec -fno-builtin -c $< -o $@
classic/swformat.o: classic/swformat.cpp
	$(CXX) $(FLAGS) -std=c++17 -mno-red-zone -ftls-model=local-exec -fno-builtin -c $< -o $@
