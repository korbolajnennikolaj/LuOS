// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

use crate::{Space, Value, MAX_RET};
use alloc::string::String;
use core::sync::atomic::AtomicU64;

fn scheduler_space() -> Result<Space, i32> {
    static SP: AtomicU64 = AtomicU64::new(0);
    crate::space_cache(&SP, "scheduler")
}

fn get_int(sp: Space, name: &str) -> Result<i64, i32> {
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.get(name, &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    Ok(out[0].as_int().unwrap_or(0))
}

pub fn tasks() -> Result<i64, i32> {
    get_int(scheduler_space()?, "tasks")
}

pub fn cores() -> Result<i64, i32> {
    get_int(scheduler_space()?, "cores")
}

pub fn ticks() -> Result<i64, i32> {
    get_int(scheduler_space()?, "ticks")
}

pub fn snapshot() -> Result<String, i32> {
    let sp = scheduler_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("snapshot", &[], &mut out)?;
    if n == 0 {
        return Ok(String::new());
    }
    match out[0] {
        Value::Str(b) => String::from_utf8(b.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Ok(String::new()),
    }
}

pub fn core_info(core: i64) -> Result<String, i32> {
    let sp = scheduler_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("core_info", &[Value::Int(core)], &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    match out[0] {
        Value::Str(b) => String::from_utf8(b.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Err(crate::ERR_PROTO),
    }
}

pub fn yield_now() -> Result<(), i32> {
    scheduler_space()?
        .call("yield", &[], &mut [Value::Nil; MAX_RET])
        .map(|_| ())
}
