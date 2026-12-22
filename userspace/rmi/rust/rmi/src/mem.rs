// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

use crate::{Msg, OK, OP_VM_MAP, OP_VM_UNMAP};
use core::alloc::{GlobalAlloc, Layout};
use core::ptr;
use core::sync::atomic::{AtomicBool, AtomicPtr, Ordering};

#[repr(C)]
struct Block {
    size: usize,
    used: bool,
    next: *mut Block,
    prev: *mut Block,
}

const HEADER: usize = core::mem::size_of::<Block>();
const MIN_SPLIT: usize = 64;
const CHUNK: usize = 64 * 1024;
const PAGE: usize = 4096;

static HEAD: AtomicPtr<Block> = AtomicPtr::new(ptr::null_mut());
static LOCK: AtomicBool = AtomicBool::new(false);

struct HeapGuard;

impl HeapGuard {
    fn lock() -> Self {
        while LOCK.compare_exchange_weak(false, true, Ordering::Acquire, Ordering::Relaxed).is_err() {
            let mut m = Msg::new(crate::OP_YIELD);
            let _ = m.ring();
        }
        Self
    }
}

impl Drop for HeapGuard {
    fn drop(&mut self) {
        LOCK.store(false, Ordering::Release);
    }
}

fn vm_map(bytes: usize) -> *mut u8 {
    let mut m = Msg::new(OP_VM_MAP);
    m.aux[0] = bytes as u64;
    if m.ring() != OK {
        return ptr::null_mut();
    }
    m.aux[0] as *mut u8
}

pub fn vm_unmap(addr: *mut u8, bytes: usize) {
    let mut m = Msg::new(OP_VM_UNMAP);
    m.aux[0] = addr as usize as u64;
    m.aux[1] = bytes as u64;
    let _ = m.ring();
}

unsafe fn add_block(b: *mut Block) {
    let old = HEAD.load(Ordering::Acquire);
    (*b).prev = ptr::null_mut();
    (*b).next = old;
    if !old.is_null() {
        (*old).prev = b;
    }
    HEAD.store(b, Ordering::Release);
}

unsafe fn grow(need: usize) -> bool {
    let bytes = match need.checked_add(HEADER + MIN_SPLIT + PAGE - 1) {
        Some(n) => n & !(PAGE - 1),
        None => return false,
    };
    if bytes > (1usize << 30) {
        return false;
    }
    let mem = vm_map(bytes);
    if mem.is_null() {
        return false;
    }
    let b = mem as *mut Block;
    (*b).size = bytes - HEADER;
    (*b).used = false;
    (*b).next = ptr::null_mut();
    (*b).prev = ptr::null_mut();
    add_block(b);
    true
}

unsafe fn split(b: *mut Block, need: usize) {
    if (*b).size >= need + HEADER + MIN_SPLIT {
        let nb = (b as *mut u8).add(HEADER + need) as *mut Block;
        (*nb).size = (*b).size - need - HEADER;
        (*nb).used = false;
        (*nb).prev = b;
        (*nb).next = (*b).next;
        if !(*nb).next.is_null() {
            (*(*nb).next).prev = nb;
        }
        (*b).next = nb;
        (*b).size = need;
    }
}

unsafe fn find_free(need: usize) -> *mut Block {
    let mut b = HEAD.load(Ordering::Acquire);
    while !b.is_null() {
        if !(*b).used && (*b).size >= need {
            return b;
        }
        b = (*b).next;
    }
    ptr::null_mut()
}

pub struct RmiAlloc;

unsafe impl GlobalAlloc for RmiAlloc {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        if layout.align() > 16 {
            return ptr::null_mut();
        }
        let _guard = HeapGuard::lock();
        let need = match layout.size().checked_add(15) {
            Some(n) => n & !15,
            None => return ptr::null_mut(),
        };
        let need = if need == 0 { 16 } else { need };
        let mut b = find_free(need);
        if b.is_null() {
            if !grow(need) {
                return ptr::null_mut();
            }
            b = find_free(need);
            if b.is_null() {
                return ptr::null_mut();
            }
        }
        split(b, need);
        (*b).used = true;
        (b as *mut u8).add(HEADER)
    }

    unsafe fn dealloc(&self, p: *mut u8, _layout: Layout) {
        if p.is_null() {
            return;
        }
        let _guard = HeapGuard::lock();
        let b = p.sub(HEADER) as *mut Block;
        (*b).used = false;
        let next = (*b).next;
        if !next.is_null() && !(*next).used && (b as usize + HEADER + (*b).size == next as usize) {
            (*b).size += HEADER + (*next).size;
            (*b).next = (*next).next;
            if !(*b).next.is_null() {
                (*(*b).next).prev = b;
            }
        }
        let prev = (*b).prev;
        if !prev.is_null() && !(*prev).used && (prev as usize + HEADER + (*prev).size == b as usize) {
            (*prev).size += HEADER + (*b).size;
            (*prev).next = (*b).next;
            if !(*prev).next.is_null() {
                (*(*prev).next).prev = prev;
            }
        }
    }
}

pub fn heap_used() -> usize {
    let _guard = HeapGuard::lock();
    unsafe {
        let mut used = 0;
        let mut b = HEAD.load(Ordering::Acquire);
        while !b.is_null() {
            if (*b).used {
                used += (*b).size;
            }
            b = (*b).next;
        }
        used
    }
}

pub const fn chunk_size() -> usize {
    CHUNK
}
