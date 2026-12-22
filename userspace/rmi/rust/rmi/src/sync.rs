// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

//! Shared-address-space native synchronization.

use core::cell::UnsafeCell;
use core::marker::PhantomData;
use core::ops::{Deref, DerefMut};

#[repr(transparent)]
struct RawMutex(UnsafeCell<u32>);

extern "C" {
    fn rmi_mutex_lock(mutex: *mut RawMutex) -> i32;
    fn rmi_mutex_unlock(mutex: *mut RawMutex) -> i32;
    fn rmi_mutex_trylock(mutex: *mut RawMutex) -> i32;
    fn rmi_cond_wait(cond: *mut RawCondvar, mutex: *mut RawMutex) -> i32;
    fn rmi_cond_signal(cond: *mut RawCondvar) -> i32;
    fn rmi_cond_broadcast(cond: *mut RawCondvar) -> i32;
}

/// Nonrecursive native mutex. Lock errors are positive libc errno values.
/// The protected value can be shared across threads when it is Send.
pub struct Mutex<T> {
    raw: RawMutex,
    value: UnsafeCell<T>,
}

unsafe impl<T: Send> Send for Mutex<T> {}
unsafe impl<T: Send> Sync for Mutex<T> {}

impl<T> Mutex<T> {
    pub const fn new(value: T) -> Self {
        Self {
            raw: RawMutex(UnsafeCell::new(0)),
            value: UnsafeCell::new(value),
        }
    }

    pub fn lock(&self) -> Result<MutexGuard<'_, T>, i32> {
        let status = unsafe { rmi_mutex_lock(&self.raw as *const _ as *mut _) };
        if status != 0 {
            return Err(status);
        }
        Ok(MutexGuard { mutex: self, _not_send: PhantomData })
    }

    /// Returns Ok(None) when the mutex is currently locked.
    pub fn try_lock(&self) -> Result<Option<MutexGuard<'_, T>>, i32> {
        let status = unsafe { rmi_mutex_trylock(&self.raw as *const _ as *mut _) };
        match status {
            0 => Ok(Some(MutexGuard { mutex: self, _not_send: PhantomData })),
            16 => Ok(None), // EBUSY
            error => Err(error),
        }
    }

    pub fn get_mut(&mut self) -> &mut T {
        self.value.get_mut()
    }

    pub fn into_inner(self) -> T {
        self.value.into_inner()
    }
}

/// RAII guard, released on drop by the thread that acquired it.
pub struct MutexGuard<'a, T> {
    mutex: &'a Mutex<T>,
    _not_send: PhantomData<*mut ()>,
}

impl<T> Deref for MutexGuard<'_, T> {
    type Target = T;

    fn deref(&self) -> &T {
        unsafe { &*self.mutex.value.get() }
    }
}

impl<T> DerefMut for MutexGuard<'_, T> {
    fn deref_mut(&mut self) -> &mut T {
        unsafe { &mut *self.mutex.value.get() }
    }
}

impl<T> Drop for MutexGuard<'_, T> {
    fn drop(&mut self) {
        if unsafe { rmi_mutex_unlock(&self.mutex.raw as *const _ as *mut _) } != 0 {
            panic!("RMI mutex unlock failed");
        }
    }
}

#[repr(transparent)]
struct RawCondvar(UnsafeCell<u32>);

/// Native condition variable. Pair with a Mutex and check the predicate
/// again after each wakeup; wakeups may be spurious.
pub struct Condvar(RawCondvar);

unsafe impl Send for Condvar {}
unsafe impl Sync for Condvar {}

impl Condvar {
    pub const fn new() -> Self {
        Self(RawCondvar(UnsafeCell::new(0)))
    }

    /// Atomically releases the mutex and waits; reacquires before return.
    /// A native failure aborts rather than return a possibly unlocked guard.
    pub fn wait<'a, T>(&self, guard: MutexGuard<'a, T>) -> MutexGuard<'a, T> {
        let status = unsafe {
            rmi_cond_wait(
                &self.0 as *const _ as *mut _,
                &guard.mutex.raw as *const _ as *mut _,
            )
        };
        if status != 0 {
            crate::exit(101);
        }
        guard
    }

    pub fn notify_one(&self) -> Result<(), i32> {
        let status = unsafe { rmi_cond_signal(&self.0 as *const _ as *mut _) };
        if status == 0 { Ok(()) } else { Err(status) }
    }

    pub fn notify_all(&self) -> Result<(), i32> {
        let status = unsafe { rmi_cond_broadcast(&self.0 as *const _ as *mut _) };
        if status == 0 { Ok(()) } else { Err(status) }
    }
}

impl Default for Condvar {
    fn default() -> Self { Self::new() }
}
