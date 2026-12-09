# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

RUSTC ?= rustc
RMI_LIB ?= ../../../../librmi_rust.rlib
LIBC = ../../libc

all: hello

hello: hello.rs $(RMI_LIB) $(LIBC)/librmi.a
	$(RUSTC) --edition 2021 --crate-type bin -C panic=abort -C linker-features=-lld --extern rmi=$(RMI_LIB) \
		-C link-arg=-nostdlib -C link-arg=-static \
		-C link-arg=$(LIBC)/rmi_start.o -C link-arg=$(LIBC)/librmi.a \
		-C link-arg=-Wl,-Ttext-segment=0x400000 -C link-arg=-Wl,--build-id=none \
		-o $@ hello.rs

clean:
	rm -f hello

.PHONY: all clean
