// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

use crate::{Space, Value, MAX_RET};
use core::fmt;
use core::sync::atomic::AtomicU64;

fn console() -> Option<Space> {
    static SP: AtomicU64 = AtomicU64::new(0);
    crate::space_cache(&SP, "console").ok()
}

pub struct Console;

impl Console {
    pub const fn new() -> Self {
        Console
    }

    pub fn write(&self, s: &str) -> Result<usize, i32> {
        let sp = console().ok_or(crate::ERR_NOENT)?;
        let mut out = [Value::Nil; MAX_RET];
        let n = sp.call("write", &[Value::Str(s.as_bytes())], &mut out)?;
        if n > 0 {
            if let Some(v) = out[0].as_int() {
                return Ok(v as usize);
            }
        }
        Ok(0)
    }

    pub fn clear(&self) -> Result<(), i32> {
        let sp = console().ok_or(crate::ERR_NOENT)?;
        let mut out = [Value::Nil; MAX_RET];
        sp.call("clear", &[], &mut out).map(|_| ())
    }

    pub fn width(&self) -> Result<i64, i32> {
        let sp = console().ok_or(crate::ERR_NOENT)?;
        let mut out = [Value::Nil; MAX_RET];
        let n = sp.get("width", &mut out)?;
        Ok(if n > 0 { out[0].as_int().unwrap_or(0) } else { 0 })
    }

    pub fn height(&self) -> Result<i64, i32> {
        let sp = console().ok_or(crate::ERR_NOENT)?;
        let mut out = [Value::Nil; MAX_RET];
        let n = sp.get("height", &mut out)?;
        Ok(if n > 0 { out[0].as_int().unwrap_or(0) } else { 0 })
    }
}

impl fmt::Write for Console {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        self.write(s).map(|_| ()).map_err(|_| fmt::Error)
    }
}

pub struct Stdout;

impl fmt::Write for Stdout {
    fn write_str(&mut self, s: &str) -> fmt::Result {
        Console.write(s).map(|_| ()).map_err(|_| fmt::Error)
    }
}

pub fn stdout() -> Stdout {
    Stdout
}

pub fn print(args: fmt::Arguments) {
    let _ = fmt::Write::write_fmt(&mut Stdout, args);
}

#[macro_export]
macro_rules! println {
    () => { $crate::console::print(format_args!("\n")) };
    ($($arg:tt)*) => { $crate::console::print(format_args!("{}\n", format_args!($($arg)*))) };
}

#[macro_export]
macro_rules! print {
    ($($arg:tt)*) => { $crate::console::print(format_args!($($arg)*)) };
}


impl Console {
    pub fn write_bytes(&self, bytes: &[u8]) -> Result<usize, i32> {
        let s = core::str::from_utf8(bytes).map_err(|_| crate::ERR_INVAL)?;
        self.write(s)?;
        Ok(bytes.len())
    }

    pub fn size(&self) -> Result<(i64, i64), i32> {
        Ok((self.width()?, self.height()?))
    }

    pub fn set_resolution(&self, width: i64, height: i64) -> Result<(), i32> {
        let sp = console().ok_or(crate::ERR_NOENT)?;
        sp.call(
            "set_resolution",
            &[Value::Int(width), Value::Int(height)],
            &mut [Value::Nil; MAX_RET],
        )
        .map(|_| ())
    }

    pub fn set_cursor(&self, visible: bool) -> Result<(), i32> {
        let sp = console().ok_or(crate::ERR_NOENT)?;
        sp.call(
            "cursor",
            &[Value::Int(visible as i64)],
            &mut [Value::Nil; MAX_RET],
        )
        .map(|_| ())
    }
}
