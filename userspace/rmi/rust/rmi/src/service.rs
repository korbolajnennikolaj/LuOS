// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

use crate::{Space, Value, MAX_RET};
use alloc::string::String;
use core::sync::atomic::AtomicU64;

fn service_space() -> Result<Space, i32> {
    static SP: AtomicU64 = AtomicU64::new(0);
    crate::space_cache(&SP, "service")
}

pub fn count() -> Result<i64, i32> {
    let mut out = [Value::Nil; MAX_RET];
    let n = service_space()?.get("count", &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    Ok(out[0].as_int().unwrap_or(0))
}

pub fn list() -> Result<String, i32> {
    let sp = service_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("list", &[], &mut out)?;
    if n == 0 {
        return Ok(String::new());
    }
    match out[0] {
        Value::Str(b) => String::from_utf8(b.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Ok(String::new()),
    }
}

pub fn state(name: &str) -> Result<String, i32> {
    let sp = service_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("state", &[Value::Str(name.as_bytes())], &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    match out[0] {
        Value::Str(b) => String::from_utf8(b.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Err(crate::ERR_PROTO),
    }
}

pub fn start(name: &str) -> Result<(), i32> {
    service_space()?
        .call("start", &[Value::Str(name.as_bytes())], &mut [Value::Nil; MAX_RET])
        .map(|_| ())
}

pub fn stop(name: &str) -> Result<(), i32> {
    service_space()?
        .call("stop", &[Value::Str(name.as_bytes())], &mut [Value::Nil; MAX_RET])
        .map(|_| ())
}

pub fn restart(name: &str) -> Result<(), i32> {
    service_space()?
        .call("restart", &[Value::Str(name.as_bytes())], &mut [Value::Nil; MAX_RET])
        .map(|_| ())
}
