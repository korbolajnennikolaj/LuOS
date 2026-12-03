// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

use crate::{Space, Value, MAX_RET};
use core::sync::atomic::AtomicU64;

fn time_space() -> Result<Space, i32> {
    static SP: AtomicU64 = AtomicU64::new(0);
    crate::space_cache(&SP, "time")
}

fn get_int(sp: Space, name: &str) -> Result<i64, i32> {
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.get(name, &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    Ok(out[0].as_int().unwrap_or(0))
}

pub fn uptime_ms() -> Result<u64, i32> {
    Ok(get_int(time_space()?, "uptime_ms")? as u64)
}

pub fn monotonic_ns() -> Result<u64, i32> {
    Ok(get_int(time_space()?, "monotonic_ns")? as u64)
}

pub fn realtime_ns() -> Result<u64, i32> {
    Ok(get_int(time_space()?, "realtime_ns")? as u64)
}

pub fn sleep_ms(ms: u64) -> Result<(), i32> {
    let sp = time_space()?;
    let mut out = [Value::Nil; MAX_RET];
    sp.call("sleep_ms", &[Value::Int(ms as i64)], &mut out).map(|_| ())
}

pub fn sleep_ns(ns: u64) -> Result<(), i32> {
    let sp = time_space()?;
    let mut out = [Value::Nil; MAX_RET];
    sp.call("sleep_ns", &[Value::Int(ns as i64)], &mut out).map(|_| ())
}

pub fn yield_now() -> Result<(), i32> {
    let sp = time_space()?;
    let mut out = [Value::Nil; MAX_RET];
    sp.call("yield", &[], &mut out).map(|_| ())
}

pub fn date() -> Result<alloc::string::String, i32> {
    let sp = time_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("date", &[], &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    match out[0] {
        Value::Str(bytes) => alloc::string::String::from_utf8(bytes.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Err(crate::ERR_PROTO),
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Duration {
    pub secs: u64,
    pub nanos: u32,
}

impl Duration {
    pub const fn from_secs(secs: u64) -> Self {
        Duration { secs, nanos: 0 }
    }

    pub const fn from_millis(ms: u64) -> Self {
        Duration { secs: ms / 1000, nanos: ((ms % 1000) * 1_000_000) as u32 }
    }

    pub const fn from_nanos(nanos: u64) -> Self {
        Duration { secs: nanos / 1_000_000_000, nanos: (nanos % 1_000_000_000) as u32 }
    }

    pub const fn is_zero(&self) -> bool {
        self.secs == 0 && self.nanos == 0
    }

    pub fn as_secs_f64(&self) -> f64 {
        self.secs as f64 + self.nanos as f64 / 1_000_000_000.0
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Instant {
    ns: u64,
}

impl Instant {
    pub fn now() -> Result<Self, i32> {
        Ok(Instant { ns: monotonic_ns()? })
    }

    pub fn elapsed(&self) -> Result<Duration, i32> {
        let now = monotonic_ns()?;
        let d = now.saturating_sub(self.ns);
        Ok(Duration::from_nanos(d))
    }

    pub fn duration_since(&self, earlier: Instant) -> Duration {
        Duration::from_nanos(self.ns.saturating_sub(earlier.ns))
    }

    pub fn nanos(&self) -> u64 {
        self.ns
    }
}

pub fn sleep(duration: Duration) -> Result<(), i32> {
    sleep_ns(duration.secs * 1_000_000_000 + duration.nanos as u64)
}
