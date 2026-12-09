# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

RUSTC ?= rustc
RMI_LIB ?= ../../../../librmi_rust.rlib
LIBC = ../../libc

all: mp_demo

# The root Makefile has no rule for the crate: when the rlib is missing,
# build it with cargo (release profile, panic = abort) and put it where
# the Rust examples expect it (librmi_rust.rlib at the repository root).
$(RMI_LIB): $(wildcard ../rmi/src/*.rs) ../rmi/Cargo.toml
	cargo build --release --manifest-path ../rmi/Cargo.toml
	cp ../rmi/target/release/librmi.rlib $@

mp_demo: mp_demo.rs $(RMI_LIB) $(LIBC)/librmi.a
	$(RUSTC) --edition 2021 --crate-type bin -C panic=abort -C linker-features=-lld --extern rmi=$(RMI_LIB) \
		-C link-arg=-nostdlib -C link-arg=-static \
		-C link-arg=$(LIBC)/rmi_start.o -C link-arg=$(LIBC)/librmi.a \
		-C link-arg=-Wl,-Ttext-segment=0x400000 -C link-arg=-Wl,--build-id=none \
		-o $@ mp_demo.rs

clean:
	rm -f mp_demo

.PHONY: all clean
