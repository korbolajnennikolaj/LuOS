// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

//! Native RMI threads, using the C SDK's stack and join management.

use alloc::boxed::Box;
use core::ffi::c_void;
use core::marker::PhantomData;
use core::ptr;

type RawThread = *mut c_void;
type Entry = unsafe extern "C" fn(*mut c_void) -> *mut c_void;

extern "C" {
    fn rmi_thread_create(out: *mut RawThread, entry: Entry, arg: *mut c_void) -> i32;
    fn rmi_thread_join(thread: RawThread, result: *mut *mut c_void) -> i32;
}

/// A native thread's unique join handle. Dropping it joins and drops the
/// result; explicitly join to observe the result or a positive errno.
#[must_use]
pub struct JoinHandle<T> {
    raw: RawThread,
    _result: PhantomData<T>,
}

unsafe impl<T: Send> Send for JoinHandle<T> {}

unsafe extern "C" fn entry<F, T>(arg: *mut c_void) -> *mut c_void
where
    F: FnOnce() -> T + Send + 'static,
    T: Send + 'static,
{
    let f = *Box::from_raw(arg.cast::<F>());
    Box::into_raw(Box::new(f())).cast()
}

/// Runs a closure on another native thread in the same address space.
/// Errors are positive libc errno values. Panics abort the process.
///
/// # Safety
/// The process must use a thread-safe global allocator (such as RmiAlloc).
/// The legacy RMI service API uses shared scratch buffers and returns
/// borrowed response bytes; callers must ensure none of those APIs or
/// references participate in concurrent access, including on the main
/// thread. Use atomics, Mutex and independent memory for worker data.
/// Likewise, any C library functions called by a worker must be thread-safe.
/// The closure must return normally, not exit via a raw thread syscall.
pub unsafe fn spawn<F, T>(f: F) -> Result<JoinHandle<T>, i32>
where
    F: FnOnce() -> T + Send + 'static,
    T: Send + 'static,
{
    let arg = Box::into_raw(Box::new(f));
    let mut raw = ptr::null_mut();
    let status = rmi_thread_create(&mut raw, entry::<F, T>, arg.cast());
    if status != 0 {
        drop(Box::from_raw(arg));
        return Err(status);
    }
    Ok(JoinHandle { raw, _result: PhantomData })
}

impl<T> JoinHandle<T> {
    fn join_inner(&mut self) -> Result<T, i32> {
        let mut result = ptr::null_mut();
        let status = unsafe { rmi_thread_join(self.raw, &mut result) };
        if status != 0 {
            return Err(status);
        }
        self.raw = ptr::null_mut();
        if result as usize == usize::MAX {
            return Err(140); // ECANCELED
        }
        if result.is_null() {
            return Err(5); // EIO: the entry did not return a boxed result.
        }
        Ok(unsafe { *Box::from_raw(result.cast::<T>()) })
    }

    pub fn join(mut self) -> Result<T, i32> {
        self.join_inner()
    }
}

impl<T> Drop for JoinHandle<T> {
    fn drop(&mut self) {
        if !self.raw.is_null() {
            let _ = self.join_inner();
        }
    }
}

/// Yields the calling native task directly rather than using a shared
/// RMI value buffer.
pub fn yield_now() {
    let _ = crate::Msg::new(crate::OP_YIELD).ring();
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::sync::Mutex;
    use alloc::sync::Arc;
    use core::sync::atomic::{AtomicU32, Ordering};

    // Exercise the language wrapper's ownership and FFI contract on the
    // host. The ring-3 executable exercises the actual native backend.
    #[no_mangle]
    unsafe extern "C" fn rmi_thread_create(
        out: *mut RawThread, entry: Entry, arg: *mut c_void,
    ) -> i32 {
        let arg = arg as usize;
        let result = std::thread::Builder::new().spawn(move || {
            entry(arg as *mut c_void) as usize
        });
        match result {
            Ok(handle) => {
                *out = Box::into_raw(Box::new(handle)).cast();
                0
            }
            Err(_) => 11,
        }
    }

    #[no_mangle]
    unsafe extern "C" fn rmi_thread_join(
        thread: RawThread, result: *mut *mut c_void,
    ) -> i32 {
        let handle = *Box::from_raw(thread.cast::<std::thread::JoinHandle<usize>>());
        match handle.join() {
            Ok(value) => {
                *result = value as *mut c_void;
                0
            }
            Err(_) => std::process::abort(),
        }
    }

    #[no_mangle]
    unsafe extern "C" fn rmi_mutex_lock(word: *mut AtomicU32) -> i32 {
        while (*word).compare_exchange_weak(0, 1, Ordering::Acquire, Ordering::Relaxed).is_err() {
            std::thread::yield_now();
        }
        0
    }

    #[no_mangle]
    unsafe extern "C" fn rmi_mutex_unlock(word: *mut AtomicU32) -> i32 {
        (*word).store(0, Ordering::Release);
        0
    }

    #[test]
    fn native_wrapper_ownership_and_guard() {
        let total = Arc::new(Mutex::new(0));
        let a = total.clone();
        let b = total.clone();
        let t1 = unsafe { spawn(move || {
            for _ in 0..10000 { *a.lock().unwrap() += 1; }
            Box::new(17)
        }) }.unwrap();
        let t2 = unsafe { spawn(move || {
            for _ in 0..10000 { *b.lock().unwrap() += 1; }
        }) }.unwrap();
        assert_eq!(*t1.join().unwrap(), 17);
        drop(t2); // joining drop
        assert_eq!(*total.lock().unwrap(), 20000);
    }
}
