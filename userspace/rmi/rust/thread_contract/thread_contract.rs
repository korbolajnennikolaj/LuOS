// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#![no_std]
#![no_main]

extern crate alloc;

use alloc::vec::Vec;
use core::panic::PanicInfo;
use core::sync::atomic::{AtomicU32, Ordering};
use rmi::{sync::{Mutex, Condvar}, thread};

#[global_allocator]
static ALLOC: rmi::mem::RmiAlloc = rmi::mem::RmiAlloc;

#[panic_handler]
fn panic(_: &PanicInfo) -> ! { rmi::exit(101) }

#[no_mangle]
pub extern "C" fn rust_eh_personality() -> i32 { 0 }

#[no_mangle]
extern "C" fn _Unwind_Resume(_: *mut core::ffi::c_void) -> ! { rmi::exit(102) }

static TOTAL: Mutex<u32> = Mutex::new(0);
static READY: Mutex<bool> = Mutex::new(false);
static WAITING: AtomicU32 = AtomicU32::new(0);
static CV: Condvar = Condvar::new();
static STARTED: AtomicU32 = AtomicU32::new(0);

#[no_mangle]
pub extern "C" fn main(_: i32, _: *const *const u8) -> i32 {
    let a = unsafe {
        thread::spawn(|| {
            STARTED.fetch_add(1, Ordering::AcqRel);
            while STARTED.load(Ordering::Acquire) < 2 { thread::yield_now(); }
            for i in 0..1000u32 {
                *TOTAL.lock().unwrap() += 1;
                // Exercise concurrent allocation and reuse of the heap.
                let v: Vec<u32> = (0..32).map(|j| i + j).collect();
                assert_eq!(v[31], i + 31);
            }
            7u32
        })
    }.unwrap();

    let b = unsafe {
        thread::spawn(|| {
            STARTED.fetch_add(1, Ordering::AcqRel);
            while STARTED.load(Ordering::Acquire) < 2 { thread::yield_now(); }
            for i in 0..1000u32 {
                *TOTAL.lock().unwrap() += 1;
                let v: Vec<u32> = (0..48).map(|j| i + j).collect();
                assert_eq!(v[47], i + 47);
            }
            11u32
        })
    }.unwrap();

    assert_eq!(a.join().unwrap(), 7);
    assert_eq!(b.join().unwrap(), 11);
    assert_eq!(*TOTAL.lock().unwrap(), 2000);
    let c = unsafe { thread::spawn(|| {
        let mut ready = READY.lock().unwrap();
        WAITING.store(1, Ordering::Release);
        while !*ready { ready = CV.wait(ready); }
        13u32
    }) }.unwrap();
    while WAITING.load(Ordering::Acquire) == 0 { thread::yield_now(); }
    {
        let mut ready = READY.lock().unwrap();
        assert!(READY.try_lock().unwrap().is_none());
        *ready = true;
        CV.notify_one().unwrap();
    }
    assert_eq!(c.join().unwrap(), 13);
    // All workers have been joined; the legacy console API is now safe.
    rmi::println!("RUST THREAD CONTRACT PASS");
    // Process contract uses the C example as an independent child.
    let status = rmi::Command::new("/process_contract")
        .args(["child", "", "a b"])
        .env("RMI_CONTRACT", "x=y")
        .current_dir("/")
        .status()
        .unwrap();
    assert_eq!(status.code(), Some(37));
    rmi::println!("RUST PROCESS CONTRACT PASS");
    0
}
