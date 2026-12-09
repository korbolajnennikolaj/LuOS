# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

RUSTC ?= rustc
RMI_LIB ?= ../../../librmi_rust.rlib

all: gpu_args

gpu_args: gpu_args.rs $(RMI_LIB)
	$(RUSTC) --edition 2021 -C panic=abort --extern rmi=$(RMI_LIB) -o $@ gpu_args.rs

run: all
	./gpu_args

clean:
	rm -f gpu_args

.PHONY: all run clean
