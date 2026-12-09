// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

use crate::{Space, Value, MAX_RET};
use alloc::string::String;
use alloc::vec::Vec;
use core::sync::atomic::AtomicU64;

fn storage_space() -> Result<Space, i32> {
    static SP: AtomicU64 = AtomicU64::new(0);
    crate::space_cache(&SP, "storage")
}

pub fn count() -> Result<i64, i32> {
    let mut out = [Value::Nil; MAX_RET];
    let n = storage_space()?.get("count", &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    Ok(out[0].as_int().unwrap_or(0))
}

pub fn devices() -> Result<String, i32> {
    let sp = storage_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("devices", &[], &mut out)?;
    if n == 0 {
        return Ok(String::new());
    }
    match out[0] {
        Value::Str(b) => String::from_utf8(b.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Ok(String::new()),
    }
}

pub fn info(index: i64) -> Result<String, i32> {
    let sp = storage_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("info", &[Value::Int(index)], &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    match out[0] {
        Value::Str(b) => String::from_utf8(b.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Err(crate::ERR_PROTO),
    }
}

pub fn read(index: i64, lba: i64, count: i64) -> Result<Vec<u8>, i32> {
    let sp = storage_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call(
        "read",
        &[Value::Int(index), Value::Int(lba), Value::Int(count)],
        &mut out,
    )?;
    if n == 0 {
        return Ok(Vec::new());
    }
    match out[0] {
        Value::Bytes(b) => Ok(b.to_vec()),
        _ => Ok(Vec::new()),
    }
}

pub fn write(index: i64, lba: i64, data: &[u8]) -> Result<i64, i32> {
    let sp = storage_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call(
        "write",
        &[Value::Int(index), Value::Int(lba), Value::Bytes(data)],
        &mut out,
    )?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    Ok(out[0].as_int().unwrap_or(0))
}

pub fn flush(index: i64) -> Result<(), i32> {
    storage_space()?
        .call("flush", &[Value::Int(index)], &mut [Value::Nil; MAX_RET])
        .map(|_| ())
}
