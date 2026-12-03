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
pub extern "C" fn main(argc: i32, _argv: *const *const u8) -> i32 {
    let con = rmi::console::Console::new();
    let _ = con.write("hello from rust rmi\n");
    let _ = rmi::time::sleep_ms(1);
    argc
}
