// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#![no_std]
#![no_main]

extern crate alloc;
extern crate rmi;

use core::panic::PanicInfo;

#[global_allocator]
static ALLOC: rmi::mem::RmiAlloc = rmi::mem::RmiAlloc;

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    rmi::exit(101)
}

#[no_mangle]
pub extern "C" fn rust_eh_personality() -> i32 {
    0
}

#[no_mangle]
pub extern "C" fn main(_argc: i32, _argv: *const *const u8) -> i32 {
    let client = match rmi::gpu::Client::open(0, rmi::gpu::API_OPENGL) {
        Ok(c) => c,
        Err(_) => return 1,
    };
    let _ = client.clear_color(0.2, 0.4, 0.6, 1.0);
    let _ = client.clear(0x4000);
    let _ = client.flush();
    let _ = client.close();
    0
}
