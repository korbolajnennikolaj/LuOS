# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

# userspace/script — the ring-3 script runtime of LuOS.
#
# Both interpreters, Lua and MicroPython, are built into one static ELF
# named /rmi-script-servant.  The kernel starts it as a process; it
# attaches to an RMI space, runs the script of that space (or serves the
# lua/python commands of the shell) and answers requests through the
# RMI doorbell.  Nothing of an interpreter is linked into the kernel any
# more.

CC      ?= gcc
AR      ?= ar
MAKE    ?= make

TOP     := ../..
RMI_LIB := $(TOP)/userspace/rmi/libc/librmi.a
GCC_INCLUDE := $(shell $(CC) -print-file-name=include)

CFLAGS = -m64 -ffreestanding -fno-builtin -nostdinc -fno-stack-protector -fno-pie -fno-pic \
         -msse -msse2 -mno-mmx -mno-red-zone -mcmodel=small \
         -fno-asynchronous-unwind-tables -fno-unwind-tables -fno-tree-loop-distribute-patterns \
         -O2 -Wall -Wextra -Wno-unused-parameter \
         -I$(TOP)/userspace/script/include -I$(GCC_INCLUDE) -I$(TOP)/userspace/rmi/libc/include \
         -I$(TOP)/userspace/rmi/libc -I$(TOP)/src/components/RMI \
         -I$(TOP)/lib -I$(TOP)/include -I$(TOP)/userspace/script -I$(TOP)/userspace/script/lua

LDFLAGS = -static -nostdlib -Wl,-Ttext-segment=0x400000 -Wl,--build-id=none

LUA_SRCS := $(wildcard lua/*.c)
LUA_OBJS := $(patsubst %.c,build/%.o,$(LUA_SRCS))
RUNTIME_SRCS := main.c serve.c compat.c lua_runtime.c py_runtime.c
RUNTIME_OBJS := $(patsubst %.c,build/%.o,$(RUNTIME_SRCS))
MPY_OBJ := micropython/build/firmware.o

all: rmi-script-servant

$(RMI_LIB): FORCE
	@$(MAKE) -C $(TOP)/userspace/rmi/libc

# The port builds with the dependency files of its own make: it has to be
# asked for every time, or a change to its sources or to mpconfigport.h
# would keep the old firmware.o in the runtime.
.PHONY: mpy-firmware
mpy-firmware:
	@$(MAKE) -C micropython

build:
	@mkdir -p build

build/%.o: %.c | build
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

build/setjmp.o: setjmp.S | build
	@mkdir -p $(dir $@)
	$(CC) -c $< -o $@

build/lua/%.o: lua/%.c | build
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

LIBGCC := $(shell $(CC) -print-libgcc-file-name)

rmi-script-servant: $(RUNTIME_OBJS) $(LUA_OBJS) mpy-firmware $(RMI_LIB) build/setjmp.o
	$(CC) $(LDFLAGS) -o $@ $(RUNTIME_OBJS) $(LUA_OBJS) build/setjmp.o $(MPY_OBJ) $(RMI_LIB) $(LIBGCC)

clean:
	rm -rf build
	@$(MAKE) -C micropython clean 2>/dev/null || true

.PHONY: all clean FORCE

FORCE:
