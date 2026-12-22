// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

//! Root RMI library for Rust servants on LuOS (RMI 1.0 / LuOS 0.11.15).
//!
//! The library is `no_std` with `alloc`. A servant is a static
//! ELF that the kernel starts in ring 3 (argv = [path, space name]) and
//! that talks to the RMI core through the "doorbell" syscall (number
//! `0x4C554F53`, "LUOS" in hex) with one `Msg` struct and a 64 KiB
//! payload buffer. Values are encoded with the wire layout of
//! `src/components/RMI/rmi_proto.h`, the same one the C servants use.
//!
//! ```
//! let sp = rmi::attach("audio_server")?;
//! sp.export("set_volume", "level:int -> int", |args, ret| {
//!     ret[0] = Value::Int(args[0].as_int().unwrap_or(0));
//!     Ok(1)
//! })?;
//! sp.serve_forever();
//! ```

//! # Processes
//!
//! `rmi::process` (re-exported at the root like `std::process`) starts
//! programs and waits for them:
//!
//! ```no_run
//! fn main() -> Result<(), i32> {
//!     let mut child = rmi::Command::new("hello").arg("world").spawn()?;
//!     let status = child.wait()?;
//!     let mut other = rmi::process::spawn("hello", &["again"])?;
//!     if other.try_wait()?.is_none() { other.kill()?; }
//!     Ok(())
//! }
//! ```
//!
//! # Scheduler
//!
//! `rmi::scheduler` reads the load of the kernel scheduler: the
//! `tasks`, `cores` and `ticks` counters, one
//! [`TaskInfo`](scheduler::TaskInfo) per task and the statistics of
//! every CPU core:
//!
//! ```no_run
//! fn main() -> Result<(), i32> {
//!     let tasks = rmi::scheduler::snapshot_tasks()?;
//!     let first = rmi::scheduler::core_stats(0)?;
//!     rmi::scheduler::yield_now()?;
//!     Ok((tasks.len(), first.running).0)
//! }
//! ```
//!
//! The example `userspace/rmi/rust/mp_demo` uses both spaces: it starts
//! children with arguments and an environment, polls them with
//! `try_wait`, kills one, lists the processes and prints a scheduler
//! snapshot. The C library offers the same two spaces as
//! `rmi/process.h` and `rmi/scheduler.h` with `mp_demo.c` as example.
//!
//! See the module docs of [`process`] and [`scheduler`] for what the
//! kernel spaces allow.

#![cfg_attr(not(test), no_std)]

extern crate alloc;
#[cfg(test)]
extern crate std;

pub use process::{Child, Command, ExitStatus, Output};

use alloc::string::String;

pub mod audio;
pub mod console;
pub mod fs;
pub mod gpu;
pub mod input;
pub mod io;
pub mod logger;
pub mod mem;
pub mod pci;
pub mod process;
pub mod scheduler;
pub mod service;
pub mod storage;
pub mod sync;
pub mod thread;
pub mod time;
pub mod usb;

use core::arch::asm;

pub const DOORBELL_NR: u64 = 0x4C55_4F53;
pub const MSG_VERSION: u32 = 1;
pub const MSG_BUF_MAX: usize = 64 * 1024;
pub const NAME_MAX: usize = 64;
pub const PATH_MAX: usize = 256;
pub const MAX_ARGS: usize = 16;
pub const MAX_RET: usize = 8;
pub const WAIT_FOREVER: u32 = u32::MAX;

/* Doorbell operations (enum rmi_op in rmi_proto.h). */
pub const OP_INFO: u32 = 0;
pub const OP_LIST: u32 = 1;
pub const OP_IMPORT: u32 = 2;
pub const OP_GET: u32 = 7;
pub const OP_SET: u32 = 8;
pub const OP_CALL: u32 = 12;
pub const OP_VAR: u32 = 9;
pub const OP_BUFFER: u32 = 10;
pub const OP_ACCESS: u32 = 11;
pub const OP_EXPORT: u32 = 15;
pub const OP_DESCRIBE: u32 = 24;
pub const OP_PARSE: u32 = 25;
pub const OP_CHECK: u32 = 26;
pub const OP_ATTACH: u32 = 16;
pub const OP_RECV: u32 = 18;
pub const OP_REPLY: u32 = 19;
pub const OP_PUBLISH: u32 = 20;
pub const OP_SUBSCRIBE: u32 = 21;
pub const OP_UNSUBSCRIBE: u32 = 22;
pub const OP_POLL_EVENT: u32 = 23;
pub const OP_VM_MAP: u32 = 29;
pub const OP_VM_UNMAP: u32 = 30;
pub const OP_EXIT: u32 = 31;
pub const OP_SLEEP: u32 = 32;
pub const OP_YIELD: u32 = 33;

pub const OK: i32 = 0;
pub const ERR_INVAL: i32 = -1;
pub const ERR_NOMEM: i32 = -2;
pub const ERR_NOENT: i32 = -3;
pub const ERR_EXIST: i32 = -4;
pub const ERR_ACCESS: i32 = -5;
pub const ERR_NOIMPL: i32 = -6;
pub const ERR_BUSY: i32 = -7;
pub const ERR_IO: i32 = -8;
pub const ERR_TOOBIG: i32 = -9;
pub const ERR_TIMEOUT: i32 = -10;
pub const ERR_NOTLOADED: i32 = -12;
pub const ERR_PROTO: i32 = -13;
pub const ERR_NOSPACE: i32 = -14;
pub const ERR_PERM: i32 = -15;
pub const ERR_INTR: i32 = -16;
pub const ERR_NOSYS: i32 = -17;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Kind {
    Named = 1,
    Global = 2,
    File = 3,
}

pub(crate) fn space_cache(cache: &core::sync::atomic::AtomicU64, name: &str) -> Result<Space, i32> {
    let v = cache.load(core::sync::atomic::Ordering::Acquire);
    if v != 0 {
        return Ok(Space(v));
    }
    let sp = Space::import(Kind::Named, name)?;
    cache.store(sp.0, core::sync::atomic::Ordering::Release);
    Ok(sp)
}

/// A typed value; `Str`/`Bytes` borrow their data from the caller (to
/// send) or from the doorbell payload (received).
#[derive(Clone, Copy, PartialEq, Debug)]
pub enum Value<'a> {
    Nil,
    Bool(bool),
    Int(i64),
    Float(f64),
    Str(&'a [u8]),
    Bytes(&'a [u8]),
}

impl Value<'static> {
    pub const fn text(s: &'static str) -> Value<'static> {
        Value::Str(s.as_bytes())
    }
}

impl<'a> Value<'a> {
    pub fn as_int(&self) -> Option<i64> {
        match self {
            Value::Int(i) => Some(*i),
            Value::Bool(b) => Some(*b as i64),
            _ => None,
        }
    }
}

/// Native implementation of an exported function: receives the decoded
/// arguments and fills up to `MAX_RET` return values (borrowed from the
/// arguments or static). Returns the number of return values or an
/// error. Must be a plain `fn` (no captures): the servant has no allocator.
pub type NativeFn = for<'b> fn(&'b [Value<'b>], &mut [Value<'b>; MAX_RET]) -> Result<usize, i32>;
/// Event subscriber: receives the event arguments.
pub type EventFn = for<'b> fn(&'b [Value<'b>]);
const NOOP: NativeFn = |_, _| Ok(0);

/// The doorbell message (`struct rmi_msg` in rmi_proto.h).
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Msg {
    pub op: u32,
    pub ver: u32,
    pub space: u64,
    pub name: [u8; NAME_MAX],
    pub path: [u8; PATH_MAX],
    pub buf: u64,
    pub buf_len: u32,
    pub buf_cap: u32,
    pub status: i32,
    pub timeout_ms: u32,
    pub aux: [u64; 4],
}

impl Msg {
    pub fn new(op: u32) -> Msg {
        Msg {
            op,
            ver: MSG_VERSION,
            space: 0,
            name: [0; NAME_MAX],
            path: [0; PATH_MAX],
            buf: 0,
            buf_len: 0,
            buf_cap: 0,
            status: 0,
            timeout_ms: 0,
            aux: [0; 4],
        }
    }

    /// One doorbell exchange. The kernel fills `status`, `aux`, `space`
    /// and (when the operation returns data) the payload buffer.
    pub fn ring(&mut self) -> i32 {
        self.ver = MSG_VERSION;
        let ptr = self as *mut Msg;
        let ret: i64;
        unsafe {
            asm!(
                "syscall",
                inout("rax") DOORBELL_NR as i64 => ret,
                in("rdi") ptr as usize,
                lateout("rcx") _,
                lateout("r11") _,
                options(nostack)
            );
        }
        if ret != 0 {
            self.status = ret as i32;
        }
        self.status
    }
}

static mut PAYLOAD: [u8; MSG_BUF_MAX] = [0; MSG_BUF_MAX];
static mut REPLY: [u8; MSG_BUF_MAX] = [0; MSG_BUF_MAX];

const MAX_EXPORTS: usize = 32;
const MAX_SUBS: usize = 32;

#[derive(Clone, Copy)]
struct Export {
    sp: u64,
    name: [u8; NAME_MAX],
    f: NativeFn,
    used: bool,
}

#[derive(Clone, Copy)]
struct Sub {
    id: i32,
    f: Option<EventFn>,
    used: bool,
}

static mut EXPORTS: [Export; MAX_EXPORTS] =
    [Export { sp: 0, name: [0; NAME_MAX], f: NOOP, used: false }; MAX_EXPORTS];
static mut SUBS: [Sub; MAX_SUBS] = [Sub { id: 0, f: None, used: false }; MAX_SUBS];

fn payload_mut() -> &'static mut [u8] {
    // SAFETY: one servant task, the buffers are only touched inside the doorbell helpers.
    unsafe { &mut *core::ptr::addr_of_mut!(PAYLOAD) }
}

fn payload(len: usize) -> &'static [u8] {
    let n = len.min(MSG_BUF_MAX);
    // SAFETY: PAYLOAD is a live static of MSG_BUF_MAX bytes.
    unsafe { core::slice::from_raw_parts(core::ptr::addr_of!(PAYLOAD) as *const u8, n) }
}

fn exports() -> &'static mut [Export; MAX_EXPORTS] {
    // SAFETY: single-task servant, no reentrant access.
    unsafe { &mut *core::ptr::addr_of_mut!(EXPORTS) }
}

fn subs() -> &'static mut [Sub; MAX_SUBS] {
    // SAFETY: single-task servant, no reentrant access.
    unsafe { &mut *core::ptr::addr_of_mut!(SUBS) }
}

fn point_at_payload(m: &mut Msg, len: usize) {
    m.buf = core::ptr::addr_of_mut!(PAYLOAD) as u64;
    m.buf_len = len as u32;
    m.buf_cap = MSG_BUF_MAX as u32;
}

fn set_text<const N: usize>(dst: &mut [u8; N], s: &[u8]) -> Result<(), i32> {
    if s.len() >= N {
        return Err(ERR_TOOBIG);
    }
    dst[..s.len()].copy_from_slice(s);
    dst[s.len()] = 0;
    Ok(())
}

fn set_name(m: &mut Msg, s: &str) -> Result<(), i32> {
    set_text(&mut m.name, s.as_bytes())
}

fn set_path(m: &mut Msg, s: &str) -> Result<(), i32> {
    set_text(&mut m.path, s.as_bytes())
}

fn cstr(buf: &[u8]) -> &[u8] {
    let n = buf.iter().position(|&c| c == 0).unwrap_or(buf.len());
    &buf[..n]
}

fn ok(st: i32) -> Result<(), i32> {
    if st == OK {
        Ok(())
    } else {
        Err(st)
    }
}

fn put<const N: usize>(out: &mut [u8], p: &mut usize, v: [u8; N]) -> Result<(), i32> {
    if *p + N > out.len() {
        return Err(ERR_TOOBIG);
    }
    out[*p..*p + N].copy_from_slice(&v);
    *p += N;
    Ok(())
}

fn blob(out: &mut [u8], p: &mut usize, b: &[u8]) -> Result<(), i32> {
    let end = *p + b.len();
    if end > out.len() {
        return Err(ERR_TOOBIG);
    }
    out[*p..end].copy_from_slice(b);
    *p = end;
    Ok(())
}

fn get<const N: usize>(inp: &[u8], p: &mut usize) -> Result<[u8; N], i32> {
    let end = *p + N;
    if end > inp.len() {
        return Err(ERR_PROTO);
    }
    let mut v = [0u8; N];
    v.copy_from_slice(&inp[*p..end]);
    *p = end;
    Ok(v)
}

fn part<'a>(inp: &'a [u8], p: &mut usize, len: usize) -> Result<&'a [u8], i32> {
    let end = *p + len;
    if end > inp.len() {
        return Err(ERR_PROTO);
    }
    let s = &inp[*p..end];
    *p = end;
    Ok(s)
}

/// Encodes a value list (u16 count + values) into `out`.
pub fn encode(out: &mut [u8], values: &[Value<'_>]) -> Result<usize, i32> {
    let mut p = 0usize;
    put(out, &mut p, (values.len() as u16).to_le_bytes())?;
    for v in values {
        match *v {
            Value::Nil => put(out, &mut p, [0u8])?,
            Value::Bool(b) => {
                put(out, &mut p, [1u8])?;
                put(out, &mut p, [b as u8])?;
            }
            Value::Int(i) => {
                put(out, &mut p, [2u8])?;
                put(out, &mut p, (i as u64).to_le_bytes())?;
            }
            Value::Float(f) => {
                put(out, &mut p, [3u8])?;
                put(out, &mut p, f.to_bits().to_le_bytes())?;
            }
            Value::Str(s) => {
                put(out, &mut p, [4u8])?;
                put(out, &mut p, (s.len() as u32).to_le_bytes())?;
                blob(out, &mut p, s)?;
            }
            Value::Bytes(b) => {
                put(out, &mut p, [5u8])?;
                put(out, &mut p, (b.len() as u32).to_le_bytes())?;
                blob(out, &mut p, b)?;
            }
        }
    }
    Ok(p)
}

/// Decodes a value list; string/bytes values borrow from `inp`.
pub fn decode<'a, const N: usize>(inp: &'a [u8], out: &mut [Value<'a>; N]) -> Result<usize, i32> {
    let mut p = 0usize;
    let n = u16::from_le_bytes(get::<2>(inp, &mut p)?) as usize;
    if n > out.len() {
        return Err(ERR_TOOBIG);
    }
    for slot in out.iter_mut().take(n) {
        *slot = match get::<1>(inp, &mut p)?[0] {
            0 => Value::Nil,
            1 => Value::Bool(get::<1>(inp, &mut p)?[0] != 0),
            2 => Value::Int(i64::from_le_bytes(get::<8>(inp, &mut p)?)),
            3 => Value::Float(f64::from_bits(u64::from_le_bytes(get::<8>(inp, &mut p)?))),
            4 => {
                let len = u32::from_le_bytes(get::<4>(inp, &mut p)?) as usize;
                Value::Str(part(inp, &mut p, len)?)
            }
            5 => {
                let len = u32::from_le_bytes(get::<4>(inp, &mut p)?) as usize;
                Value::Bytes(part(inp, &mut p, len)?)
            }
            _ => return Err(ERR_PROTO),
        };
    }
    Ok(n)
}

/// An RMI space handle (0 = invalid).
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Space(pub u64);

impl Space {
    /// NAMED: kernel space name; GLOBAL: reservation name; FILE: path of the .rmi.
    pub fn import(kind: Kind, name_or_path: &str) -> Result<Space, i32> {
        let mut m = Msg::new(OP_IMPORT);
        m.aux[0] = kind as u64;
        if kind == Kind::File {
            set_path(&mut m, name_or_path)?;
        } else {
            /* The kernel reads NAMED/GLOBAL names from msg.name and only
             * FILE paths from msg.path; sending a name in path made every
             * named-space import fail with ERR_NOENT. */
            set_name(&mut m, name_or_path)?;
        }
        if m.ring() != OK {
            return Err(m.status);
        }
        if m.space == 0 {
            return Err(ERR_PROTO);
        }
        Ok(Space(m.space))
    }

    /// Reads a variable; the returned values borrow the doorbell payload
    /// and stay valid until the next doorbell exchange.
    pub fn get(&self, name: &str, out: &mut [Value<'static>; MAX_RET]) -> Result<usize, i32> {
        let mut m = Msg::new(OP_GET);
        m.space = self.0;
        set_name(&mut m, name)?;
        point_at_payload(&mut m, 0);
        if m.ring() != OK {
            return Err(m.status);
        }
        decode(payload(m.buf_len as usize), out)
    }

    pub fn set(&self, name: &str, v: Value<'_>) -> Result<(), i32> {
        let mut m = Msg::new(OP_SET);
        m.space = self.0;
        set_name(&mut m, name)?;
        let n = encode(payload_mut(), &[v])?;
        point_at_payload(&mut m, n);
        ok(m.ring())
    }

    /// Declares a variable in this space (`rmi_var` in the C API).
    /// `ty` is one of the RMI type numbers (0=nil .. 5=bytes).
    pub fn var(&self, name: &str, ty: i32, init: Option<Value<'_>>, access: i32) -> Result<(), i32> {
        let mut m = Msg::new(OP_VAR);
        m.space = self.0;
        set_name(&mut m, name)?;
        m.aux[0] = ty as u64;
        m.aux[1] = access as i64 as u64;
        if let Some(v) = init {
            let n = encode(payload_mut(), &[v])?;
            point_at_payload(&mut m, n);
        }
        ok(m.ring())
    }

    /// Allocates a shared buffer (`rmi_buffer` in the C API).
    pub fn buffer(&self, name: &str, size: u32) -> Result<(), i32> {
        let mut m = Msg::new(OP_BUFFER);
        m.space = self.0;
        set_name(&mut m, name)?;
        m.aux[0] = size as u64;
        ok(m.ring())
    }

    /// Reads the access role of a symbol.
    pub fn access_get(&self, name: &str) -> Result<i32, i32> {
        let mut m = Msg::new(OP_ACCESS);
        m.space = self.0;
        set_name(&mut m, name)?;
        m.aux[0] = -1i64 as u64;
        let st = m.ring();
        if st != OK {
            return Err(st);
        }
        Ok(m.aux[1] as u32 as i32)
    }

    /// Changes the access role of a symbol.
    pub fn access_set(&self, name: &str, access: i32) -> Result<(), i32> {
        let mut m = Msg::new(OP_ACCESS);
        m.space = self.0;
        set_name(&mut m, name)?;
        m.aux[0] = access as i64 as u64;
        ok(m.ring())
    }

    /// Writes the canonical .rmi description into `out`; returns its length.
    pub fn describe(&self, out: &mut [u8]) -> Result<usize, i32> {
        let mut m = Msg::new(OP_DESCRIBE);
        m.space = self.0;
        point_at_payload(&mut m, 0);
        let st = m.ring();
        if st != OK {
            return Err(st);
        }
        let n = m.buf_len as usize;
        if n > out.len() {
            return Err(ERR_TOOBIG);
        }
        out[..n].copy_from_slice(payload(n));
        Ok(n)
    }

    /// Calls `fn_name`; the return values borrow the doorbell payload.
    pub fn call(&self, fn_name: &str, args: &[Value<'_>], out: &mut [Value<'static>; MAX_RET]) -> Result<usize, i32> {
        let mut m = Msg::new(OP_CALL);
        m.space = self.0;
        set_name(&mut m, fn_name)?;
        m.aux[0] = MAX_RET as u64;
        let n = encode(payload_mut(), args)?;
        point_at_payload(&mut m, n);
        if m.ring() != OK {
            return Err(m.status);
        }
        decode(payload(m.buf_len as usize), out)
    }

    pub fn publish(&self, event: &str, args: &[Value<'_>]) -> Result<(), i32> {
        let mut m = Msg::new(OP_PUBLISH);
        m.space = self.0;
        set_name(&mut m, event)?;
        let n = encode(payload_mut(), args)?;
        point_at_payload(&mut m, n);
        ok(m.ring())
    }

    /// Subscribes to an event; `cb` runs inside `Space::poll`. Returns the subscription id.
    pub fn subscribe(&self, event: &str, cb: EventFn) -> Result<i32, i32> {
        let mut m = Msg::new(OP_SUBSCRIBE);
        m.space = self.0;
        set_name(&mut m, event)?;
        if m.ring() != OK {
            return Err(m.status);
        }
        let id = m.aux[0] as u32 as i32;
        match subs().iter_mut().find(|s| !s.used) {
            Some(s) => {
                s.used = true;
                s.id = id;
                s.f = Some(cb);
                Ok(id)
            }
            None => Err(ERR_TOOBIG),
        }
    }

    pub fn unsubscribe(&self, sub_id: i32) -> Result<(), i32> {
        let mut m = Msg::new(OP_UNSUBSCRIBE);
        m.space = self.0;
        m.aux[0] = sub_id as u32 as u64;
        let st = m.ring();
        if let Some(s) = subs().iter_mut().find(|s| s.used && s.id == sub_id) {
            s.used = false;
            s.f = None;
        }
        ok(st)
    }

    /// Binds `f` as the implementation of `fn_name` in this space (a servant side call).
    pub fn export(&self, fn_name: &str, sig: &str, f: NativeFn) -> Result<(), i32> {
        let mut m = Msg::new(OP_EXPORT);
        m.space = self.0;
        set_name(&mut m, fn_name)?;
        set_path(&mut m, sig)?; /* the C library sends the signature in both places */
        m.aux[0] = 1;
        let s = sig.as_bytes();
        if s.len() >= MSG_BUF_MAX {
            return Err(ERR_TOOBIG);
        }
        payload_mut()[..s.len()].copy_from_slice(s);
        point_at_payload(&mut m, s.len());
        if m.ring() != OK {
            return Err(m.status);
        }
        match exports().iter_mut().find(|e| !e.used) {
            Some(e) => {
                e.used = true;
                e.sp = self.0;
                e.f = f;
                set_text(&mut e.name, fn_name.as_bytes())?;
                Ok(())
            }
            None => Err(ERR_TOOBIG),
        }
    }

    /// Waits up to `timeout_ms` for an incoming call and dispatches it.
    /// `Ok(true)` = one call served, `Ok(false)` = timeout.
    pub fn serve(&self, timeout_ms: u32) -> Result<bool, i32> {
        let mut m = Msg::new(OP_RECV);
        m.space = self.0;
        m.timeout_ms = timeout_ms;
        point_at_payload(&mut m, 0);
        let st = m.ring();
        if st == ERR_TIMEOUT {
            return Ok(false);
        }
        if st != OK {
            return Err(st);
        }
        let seq = m.aux[0];
        let name = cstr(&m.name);
        let f = exports()
            .iter()
            .find(|e| e.used && e.sp == self.0 && cstr(&e.name) == name)
            .map(|e| e.f);
        let mut args = [Value::Nil; MAX_ARGS];
        let mut ret = [Value::Nil; MAX_RET];
        let (status, nret) = match f {
            None => (ERR_NOENT, 0),
            Some(f) => match decode(payload(m.buf_len as usize), &mut args) {
                Err(e) => (e, 0),
                Ok(n) => match f(&args[..n], &mut ret) {
                    Ok(c) => (OK, c.min(MAX_RET)),
                    Err(e) => (e, 0),
                },
            },
        };
        let mut r = Msg::new(OP_REPLY);
        r.space = self.0;
        r.aux[0] = status as u32 as u64;
        r.aux[1] = seq;
        if status == OK {
            // SAFETY: REPLY is only written here, before it is sent.
            let reply = unsafe { &mut *core::ptr::addr_of_mut!(REPLY) };
            match encode(reply, &ret[..nret]) {
                Ok(len) => {
                    r.buf = core::ptr::addr_of_mut!(REPLY) as u64;
                    r.buf_len = len as u32;
                    r.buf_cap = MSG_BUF_MAX as u32;
                }
                Err(e) => r.aux[0] = e as u32 as u64,
            }
        }
        let st = r.ring();
        if st != OK {
            return Err(st);
        }
        Ok(true)
    }

    /// Serves until the kernel stops the servant; returns the error.
    pub fn serve_forever(&self) -> i32 {
        loop {
            if let Err(e) = self.serve(WAIT_FOREVER) {
                return e;
            }
        }
    }

    /// Delivers one queued event (or waits for one); returns how many callbacks ran (0 or 1).
    pub fn poll(timeout_ms: u32) -> usize {
        let mut m = Msg::new(OP_POLL_EVENT);
        m.timeout_ms = timeout_ms;
        point_at_payload(&mut m, 0);
        if m.ring() != OK {
            return 0;
        }
        let id = m.aux[0] as u32 as i32;
        let cb = subs().iter().find(|s| s.used && s.id == id).and_then(|s| s.f);
        match cb {
            Some(cb) => {
                let mut args = [Value::Nil; MAX_ARGS];
                let n = match decode(payload(m.buf_len as usize), &mut args) {
                    Ok(n) => n,
                    Err(_) => return 0,
                };
                cb(&args[..n]);
                1
            }
            None => 0,
        }
    }
}

/// Parses a .rmi description (`rmi_parse` in the C API).
pub fn parse(name: &str, text: &str, base_dir: &str) -> Result<Space, i32> {
    let mut m = Msg::new(OP_PARSE);
    set_name(&mut m, name)?;
    set_path(&mut m, base_dir)?;
    let bytes = text.as_bytes();
    if bytes.len() >= MSG_BUF_MAX {
        return Err(ERR_TOOBIG);
    }
    payload_mut()[..bytes.len()].copy_from_slice(bytes);
    point_at_payload(&mut m, bytes.len());
    let st = m.ring();
    if st != OK {
        return Err(st);
    }
    if m.space == 0 {
        return Err(ERR_PROTO);
    }
    Ok(Space(m.space))
}

/// Validates a .rmi description; returns the error text or None.
pub fn check(text: &str) -> Option<String> {
    let mut m = Msg::new(OP_CHECK);
    let bytes = text.as_bytes();
    if bytes.len() >= MSG_BUF_MAX {
        return Some("description too large".into());
    }
    payload_mut()[..bytes.len()].copy_from_slice(bytes);
    point_at_payload(&mut m, bytes.len());
    if m.ring() != OK {
        return Some("doorbell failed".into());
    }
    let n = m.buf_len as usize;
    if n > 1 && payload(n)[0] != 0 {
        match core::str::from_utf8(&payload(n)[..n - 1]) {
            Ok(s) => Some(String::from(s)),
            Err(_) => Some(String::from("invalid UTF-8 in the error text")),
        }
    } else {
        None
    }
}

/// Servant entry: becomes the implementation of `name` (argv[1]).
pub fn attach(name: &str) -> Result<Space, i32> {
    let mut m = Msg::new(OP_ATTACH);
    set_name(&mut m, name)?;
    if m.ring() != OK {
        return Err(m.status);
    }
    if m.space == 0 {
        return Err(ERR_PROTO);
    }
    Ok(Space(m.space))
}

/// Protocol version reported by the kernel (RMI_OP_INFO).
pub fn version() -> Result<u64, i32> {
    let mut m = Msg::new(OP_INFO);
    let st = m.ring();
    if st != OK {
        return Err(st);
    }
    Ok(m.aux[0])
}

/// Leaves the servant through the RMI doorbell.
pub fn exit(code: i32) -> ! {
    let mut m = Msg::new(OP_EXIT);
    m.aux[0] = code as u32 as u64;
    loop {
        m.ring();
    }
}
