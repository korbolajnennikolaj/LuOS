# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

RUSTC ?= rustc
CARGO ?= cargo
RMI_LIB ?= ../../../../librmi_rust.rlib
LIBC = ../../libc

all: thread_contract

$(RMI_LIB): $(wildcard ../rmi/src/*.rs) ../rmi/Cargo.toml
	$(CARGO) build --release --manifest-path ../rmi/Cargo.toml
	cp ../rmi/target/release/librmi.rlib $@

thread_contract: thread_contract.rs $(RMI_LIB) $(LIBC)/librmi.a
	$(RUSTC) --edition 2021 --crate-type bin -C panic=abort --extern rmi=$(RMI_LIB) \
		-C link-arg=-nostdlib -C link-arg=-static \
		-C link-arg=$(LIBC)/rmi_start.o -C link-arg=$(LIBC)/librmi.a \
		-C link-arg=-Wl,-Ttext-segment=0x400000 -C link-arg=-Wl,--build-id=none \
		-o $@ $<

clean:
	rm -f thread_contract

.PHONY: all clean
