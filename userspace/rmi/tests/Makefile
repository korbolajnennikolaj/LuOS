# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

CC ?= gcc
CFLAGS = -O2 -Wall -Wextra -I../../.. -I../../../src -I../../../src/components/RMI -I$(shell $(CC) -print-file-name=include)
RMI_LIB = ../libc/librmi.a

all: test_wire test_math test_format test_gl_sigs

test_wire: test_wire.c ../../../src/components/RMI/rmi_wire.c ../../../src/components/RMI/rmi.h ../../../src/components/RMI/rmi_proto.h
	$(CC) $(CFLAGS) -o $@ test_wire.c ../../../src/components/RMI/rmi_wire.c

test_math: test_math.c ../libc/rmi_math.o
	$(CC) $(CFLAGS) -I../libc/include -o $@ test_math.c ../libc/rmi_math.o

test_gl_sigs: test_gl_sigs.c ../../../src/drivers/GPU/mesa_sigs.c
	$(CC) $(CFLAGS) -D'MAX(a,b)=((a)>(b)?(a):(b))' -o $@ test_gl_sigs.c ../../../src/drivers/GPU/mesa_sigs.c

test_format: test_format.c ../libc/rmi_libc.o ../libc/rmi_math.o ../libc/rmi_ctype.o
	$(CC) -m64 -ffreestanding -fno-builtin -nostdinc -fno-stack-protector -mno-red-zone -mcmodel=small \
	      -msse -msse2 -mno-mmx -O2 -Wall -Wextra -I../libc/include -I../libc -I../../../src/components/RMI \
	      -I$(shell $(CC) -print-file-name=include) -c test_format.c -o test_format.o
	ld -static -nostdlib -e _start -o $@ test_format.o ../libc/rmi_libc.o ../libc/rmi_math.o ../libc/rmi_ctype.o

run: all
	./test_wire
	./test_math
	./test_format
	./test_gl_sigs
	./test_gpu_build.sh
	python3 test_bindings.py

clean:
	rm -f test_wire test_math test_format test_gl_sigs test_format.o

.PHONY: all run clean
