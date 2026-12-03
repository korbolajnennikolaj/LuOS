// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

use crate::{Space, Value, MAX_RET};
use alloc::string::String;
use core::sync::atomic::AtomicU64;

fn logger_space() -> Result<Space, i32> {
    static SP: AtomicU64 = AtomicU64::new(0);
    crate::space_cache(&SP, "logger")
}

fn get_int(sp: Space, name: &str) -> Result<i64, i32> {
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.get(name, &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    Ok(out[0].as_int().unwrap_or(0))
}

pub fn buffer_used() -> Result<i64, i32> {
    get_int(logger_space()?, "buffer_used")
}

pub fn messages() -> Result<i64, i32> {
    get_int(logger_space()?, "messages")
}

pub fn dropped() -> Result<i64, i32> {
    get_int(logger_space()?, "dropped")
}

pub fn dump(count: i64) -> Result<String, i32> {
    let sp = logger_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("dump", &[Value::Int(count)], &mut out)?;
    if n == 0 {
        return Ok(String::new());
    }
    match out[0] {
        Value::Str(b) => String::from_utf8(b.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Ok(String::new()),
    }
}

pub fn log(level: &str, message: &str) -> Result<(), i32> {
    logger_space()?
        .call(
            "log",
            &[Value::Str(level.as_bytes()), Value::Str(message.as_bytes())],
            &mut [Value::Nil; MAX_RET],
        )
        .map(|_| ())
}

pub fn set_level(output: i64, level: &str) -> Result<(), i32> {
    logger_space()?
        .call(
            "set_level",
            &[Value::Int(output), Value::Str(level.as_bytes())],
            &mut [Value::Nil; MAX_RET],
        )
        .map(|_| ())
}

pub fn level_name(level: i64) -> Result<String, i32> {
    let sp = logger_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("level_name", &[Value::Int(level)], &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    match out[0] {
        Value::Str(b) => String::from_utf8(b.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Err(crate::ERR_PROTO),
    }
}
