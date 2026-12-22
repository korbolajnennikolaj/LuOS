# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

include ../../../micropython/py/mkenv.mk

# qstr definitions (must come before including py.mk)
QSTR_DEFS = qstrdefsport.h

# gcc's own "freestanding" headers (stdint.h, stdbool.h, stdarg.h, float.h, ...)
GCC_INCLUDE := $(shell $(CC) -print-file-name=include)

MICROPY_ROM_TEXT_COMPRESSION ?= 0

# The port is built into the ring-3 script runtime (userspace/script), not
# into the kernel: small code model, the freestanding libc of the RMI
# servants supplies malloc/printf/stdio, and the RMI doorbell replaces the
# kernel headers the port used before.
CFLAGS += -m64 -ffreestanding -O2 -Wall -Wextra \
	-nostdinc -fno-builtin -fno-stack-protector -fno-pie -fno-pic \
	-mno-red-zone -mcmodel=small \
	-fno-tree-loop-distribute-patterns \
	-msse -msse2 -mno-mmx \
	-Wno-error \
	-I. -I$(TOP) -I$(BUILD) \
	-I$(GCC_INCLUDE) \
	-I../../../userspace/rmi/libc/include \
	-I../../../userspace/rmi/libc \
	-I../../../src/components/RMI \
	-I../../../include -I../../../src -I.. -I../../../lib

LDFLAGS += -r -nostdlib

SRC_C = \
	main.c \
	mphalport.c \
	modrandom.c \
	modtime.c \
	modmultiprocessing.c \
	modos.c \
	modfile.c \
	modrmi.c \
	shared/readline/readline.c \
	shared/runtime/pyexec.c \
	shared/runtime/gchelper_generic.c \
	shared/runtime/interrupt_char.c \

SRC_QSTR += main.c modrandom.c modtime.c modmultiprocessing.c modos.c modfile.c mphalport.c modrmi.c
SRC_QSTR += shared/readline/readline.c shared/runtime/pyexec.c

include $(TOP)/py/py.mk

# mkrules.mk makes the generation of qstrdefs/root_pointers/mpversion an
# order-only dependency of $(OBJ), so $(OBJ) must list every object file
# (the MicroPython core and the port) or some files would be compiled
# before the generated headers exist.
OBJ += $(PY_O)
OBJ += $(addprefix $(BUILD)/, $(SRC_C:.c=.o))

all: $(BUILD)/firmware.o

$(BUILD)/firmware.o: $(OBJ)
	$(ECHO) "LINK $@"
	$(Q)$(LD) $(LDFLAGS) -o $@ $^

include $(TOP)/py/mkrules.mk
