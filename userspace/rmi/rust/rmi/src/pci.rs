// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

use crate::{Space, Value, MAX_RET};
use alloc::string::String;
use core::sync::atomic::AtomicU64;

fn pci_space() -> Result<Space, i32> {
    static SP: AtomicU64 = AtomicU64::new(0);
    crate::space_cache(&SP, "pci")
}

pub fn count() -> Result<i64, i32> {
    let mut out = [Value::Nil; MAX_RET];
    let n = pci_space()?.get("count", &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    Ok(out[0].as_int().unwrap_or(0))
}

pub fn devices() -> Result<String, i32> {
    let sp = pci_space()?;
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

pub fn device(index: i64) -> Result<String, i32> {
    let sp = pci_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("device", &[Value::Int(index)], &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    match out[0] {
        Value::Str(b) => String::from_utf8(b.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Err(crate::ERR_PROTO),
    }
}

pub fn bars(index: i64) -> Result<String, i32> {
    let sp = pci_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("bars", &[Value::Int(index)], &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    match out[0] {
        Value::Str(b) => String::from_utf8(b.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Err(crate::ERR_PROTO),
    }
}

pub fn config_read(index: i64, offset: i64) -> Result<i64, i32> {
    let sp = pci_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("config_read", &[Value::Int(index), Value::Int(offset)], &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    Ok(out[0].as_int().unwrap_or(0))
}
