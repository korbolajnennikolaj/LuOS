// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

use crate::{Space, Value, MAX_RET};
use alloc::vec::Vec;
use alloc::string::ToString;
use core::sync::atomic::AtomicU64;

fn process_space() -> Result<Space, i32> {
    static SP: AtomicU64 = AtomicU64::new(0);
    crate::space_cache(&SP, "process")
}

pub fn id() -> Result<i32, i32> {
    let sp = process_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.get("pid", &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    Ok(out[0].as_int().unwrap_or(-1) as i32)
}

pub fn spawn(path: &str, args: &[&str]) -> Result<i32, i32> {
    let sp = process_space()?;
    let mut packed = Vec::new();
    for a in args {
        packed.extend_from_slice(a.as_bytes());
        packed.push(0);
    }
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call(
        "spawn",
        &[Value::Str(path.as_bytes()), Value::Bytes(&packed)],
        &mut out,
    )?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    let pid = out[0].as_int().unwrap_or(-1);
    if pid < 0 {
        return Err(crate::ERR_IO);
    }
    Ok(pid as i32)
}

pub fn wait(pid: i32) -> Result<i32, i32> {
    let sp = process_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("wait", &[Value::Int(pid as i64)], &mut out)?;
    Ok(if n > 0 { out[0].as_int().unwrap_or(0) as i32 } else { 0 })
}

pub fn kill(pid: i32) -> Result<(), i32> {
    let sp = process_space()?;
    let mut out = [Value::Nil; MAX_RET];
    sp.call("kill", &[Value::Int(pid as i64)], &mut out).map(|_| ())
}

pub fn exit(code: i32) -> ! {
    crate::exit(code)
}

pub struct Command {
    program: alloc::string::String,
    args: Vec<alloc::string::String>,
}

impl Command {
    pub fn new(program: &str) -> Self {
        Command { program: program.to_string(), args: Vec::new() }
    }

    pub fn arg(mut self, arg: &str) -> Self {
        self.args.push(arg.to_string());
        self
    }

    pub fn args<I: IntoIterator<Item = S>, S: AsRef<str>>(mut self, args: I) -> Self {
        for a in args {
            self.args.push(a.as_ref().to_string());
        }
        self
    }

    pub fn spawn(&self) -> Result<i32, i32> {
        let refs: Vec<&str> = self.args.iter().map(|s| s.as_str()).collect();
        spawn(&self.program, &refs)
    }

    pub fn status(&self) -> Result<i32, i32> {
        let pid = self.spawn()?;
        wait(pid)
    }
}
