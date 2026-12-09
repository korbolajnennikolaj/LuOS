// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

use crate::{Space, Value, MAX_RET};
use alloc::string::String;
use core::sync::atomic::AtomicU64;

pub const DIR_PLAYBACK: i64 = 0;
pub const DIR_CAPTURE: i64 = 1;
pub const FMT_S16_LE: i64 = 1;

fn audio_space() -> Result<Space, i32> {
    static SP: AtomicU64 = AtomicU64::new(0);
    crate::space_cache(&SP, "audio")
}

fn call_str(sp: Space, op: &str, args: &[Value<'_>]) -> Result<String, i32> {
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call(op, args, &mut out)?;
    if n == 0 {
        return Ok(String::new());
    }
    match out[0] {
        Value::Str(b) => String::from_utf8(b.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Ok(String::new()),
    }
}

fn call_int(sp: Space, op: &str, args: &[Value<'_>]) -> Result<i64, i32> {
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call(op, args, &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    Ok(out[0].as_int().unwrap_or(0))
}

pub fn device_count() -> Result<i64, i32> {
    call_int(audio_space()?, "device_count", &[])
}

pub fn default_device() -> Result<i64, i32> {
    call_int(audio_space()?, "default_device", &[])
}

pub fn route_mask() -> Result<i64, i32> {
    call_int(audio_space()?, "route_mask", &[])
}

pub fn devices() -> Result<String, i32> {
    call_str(audio_space()?, "devices", &[])
}

pub fn device(index: i64) -> Result<String, i32> {
    call_str(audio_space()?, "device", &[Value::Int(index)])
}

pub fn volume(dev: i64, dir: i64) -> Result<i64, i32> {
    call_int(audio_space()?, "volume", &[Value::Int(dev), Value::Int(dir)])
}

pub fn set_volume(dev: i64, dir: i64, value: i64) -> Result<(), i32> {
    audio_space()?
        .call(
            "set_volume",
            &[Value::Int(dev), Value::Int(dir), Value::Int(value)],
            &mut [Value::Nil; MAX_RET],
        )
        .map(|_| ())
}

pub fn mute(dev: i64, dir: i64) -> Result<bool, i32> {
    Ok(call_int(audio_space()?, "mute", &[Value::Int(dev), Value::Int(dir)])? != 0)
}

pub fn set_mute(dev: i64, dir: i64, value: bool) -> Result<(), i32> {
    audio_space()?
        .call(
            "set_mute",
            &[Value::Int(dev), Value::Int(dir), Value::Int(value as i64)],
            &mut [Value::Nil; MAX_RET],
        )
        .map(|_| ())
}

pub fn tone(dev: i64, freq: i64, ms: i64, amp: i64) -> Result<(), i32> {
    audio_space()?
        .call(
            "tone",
            &[Value::Int(dev), Value::Int(freq), Value::Int(ms), Value::Int(amp)],
            &mut [Value::Nil; MAX_RET],
        )
        .map(|_| ())
}

pub fn route_add(dev: i64) -> Result<(), i32> {
    audio_space()?
        .call("route_add", &[Value::Int(dev)], &mut [Value::Nil; MAX_RET])
        .map(|_| ())
}

pub fn route_remove(dev: i64) -> Result<(), i32> {
    audio_space()?
        .call("route_remove", &[Value::Int(dev)], &mut [Value::Nil; MAX_RET])
        .map(|_| ())
}

pub fn route_reset() -> Result<(), i32> {
    audio_space()?
        .call("route_reset", &[], &mut [Value::Nil; MAX_RET])
        .map(|_| ())
}

pub fn open(dev: i64, dir: i64, rate: i64, channels: i64) -> Result<(), i32> {
    audio_space()?
        .call(
            "open",
            &[Value::Int(dev), Value::Int(dir), Value::Int(rate), Value::Int(channels)],
            &mut [Value::Nil; MAX_RET],
        )
        .map(|_| ())
}

pub fn write(dev: i64, data: &[u8]) -> Result<i64, i32> {
    let mut out = [Value::Nil; MAX_RET];
    let n = audio_space()?.call(
        "write",
        &[Value::Int(dev), Value::Bytes(data)],
        &mut out,
    )?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    Ok(out[0].as_int().unwrap_or(0))
}

pub fn start(dev: i64, dir: i64) -> Result<(), i32> {
    audio_space()?
        .call("start", &[Value::Int(dev), Value::Int(dir)], &mut [Value::Nil; MAX_RET])
        .map(|_| ())
}

pub fn stop(dev: i64, dir: i64) -> Result<(), i32> {
    audio_space()?
        .call("stop", &[Value::Int(dev), Value::Int(dir)], &mut [Value::Nil; MAX_RET])
        .map(|_| ())
}

pub fn drain(dev: i64, timeout_ms: i64) -> Result<(), i32> {
    audio_space()?
        .call("drain", &[Value::Int(dev), Value::Int(timeout_ms)], &mut [Value::Nil; MAX_RET])
        .map(|_| ())
}
