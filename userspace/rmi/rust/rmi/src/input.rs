// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

use crate::{Space, Value, MAX_RET};
use alloc::string::String;
use core::sync::atomic::AtomicU64;

fn keyboard_space() -> Result<Space, i32> {
    static SP: AtomicU64 = AtomicU64::new(0);
    crate::space_cache(&SP, "keyboard")
}

fn mouse_space() -> Result<Space, i32> {
    static SP: AtomicU64 = AtomicU64::new(0);
    crate::space_cache(&SP, "mouse")
}

fn call_str(sp: Space, name: &str, args: &[Value<'_>]) -> Result<String, i32> {
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call(name, args, &mut out)?;
    if n == 0 {
        return Ok(String::new());
    }
    match out[0] {
        Value::Str(bytes) => String::from_utf8(bytes.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Ok(String::new()),
    }
}

fn call_int(sp: Space, name: &str, args: &[Value<'_>]) -> Result<i64, i32> {
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call(name, args, &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    Ok(out[0].as_int().unwrap_or(0))
}

pub fn key_event() -> Result<String, i32> {
    call_str(keyboard_space()?, "key_event", &[])
}

pub fn has_key() -> Result<bool, i32> {
    Ok(call_int(keyboard_space()?, "has_key", &[])? != 0)
}

pub fn pressed(scancode: u8) -> Result<bool, i32> {
    Ok(call_int(keyboard_space()?, "pressed", &[Value::Int(scancode as i64)])? != 0)
}

pub fn key_char(scancode: u8) -> Result<char, i32> {
    let v = call_int(keyboard_space()?, "char", &[Value::Int(scancode as i64)])?;
    Ok(char::from_u32(v as u32).unwrap_or('\0'))
}

pub fn set_leds(caps: bool, num: bool, scroll: bool) -> Result<(), i32> {
    keyboard_space()?
        .call(
            "set_leds",
            &[Value::Int(caps as i64), Value::Int(num as i64), Value::Int(scroll as i64)],
            &mut [Value::Nil; MAX_RET],
        )
        .map(|_| ())
}

pub fn keyboard_state() -> Result<String, i32> {
    call_str(keyboard_space()?, "state", &[])
}

pub fn mouse_state() -> Result<String, i32> {
    call_str(mouse_space()?, "state", &[])
}

pub fn mouse_x() -> Result<i64, i32> {
    call_int(mouse_space()?, "x", &[])
}

pub fn mouse_y() -> Result<i64, i32> {
    call_int(mouse_space()?, "y", &[])
}

pub fn mouse_wheel() -> Result<i64, i32> {
    call_int(mouse_space()?, "wheel", &[])
}

pub fn mouse_left() -> Result<bool, i32> {
    Ok(call_int(mouse_space()?, "left", &[])? != 0)
}

pub fn mouse_right() -> Result<bool, i32> {
    Ok(call_int(mouse_space()?, "right", &[])? != 0)
}

pub fn mouse_middle() -> Result<bool, i32> {
    Ok(call_int(mouse_space()?, "middle", &[])? != 0)
}

pub fn mouse_reset() -> Result<(), i32> {
    mouse_space()?
        .call("reset", &[], &mut [Value::Nil; MAX_RET])
        .map(|_| ())
}

pub fn mouse_type() -> Result<String, i32> {
    call_str(mouse_space()?, "type", &[])
}

#[derive(Clone, Debug, Default)]
pub struct Key {
    pub code: i64,
    pub scancode: u8,
    pub ch: char,
    pub ctrl: bool,
    pub shift: bool,
    pub alt: bool,
    pub enter: bool,
    pub backspace: bool,
}

pub fn key() -> Result<Option<Key>, i32> {
    let text = match key_event() {
        Ok(t) => t,
        Err(e) if e == crate::ERR_NOENT => return Ok(None),
        Err(e) => return Err(e),
    };
    let mut k = Key::default();
    for part in text.split(' ') {
        if let Some(v) = part.strip_prefix("code=") {
            k.code = v.parse().unwrap_or(0);
        } else if let Some(v) = part.strip_prefix("scancode=") {
            k.scancode = v.parse().unwrap_or(0);
        } else if let Some(v) = part.strip_prefix("ch=") {
            k.ch = char::from_u32(v.parse().unwrap_or(0)).unwrap_or('\0');
        } else if let Some(v) = part.strip_prefix("ctrl=") {
            k.ctrl = v == "1";
        } else if let Some(v) = part.strip_prefix("shift=") {
            k.shift = v == "1";
        } else if let Some(v) = part.strip_prefix("alt=") {
            k.alt = v == "1";
        } else if let Some(v) = part.strip_prefix("enter=") {
            k.enter = v == "1";
        } else if let Some(v) = part.strip_prefix("backspace=") {
            k.backspace = v == "1";
        }
    }
    Ok(Some(k))
}

#[derive(Clone, Debug, Default)]
pub struct MouseState {
    pub x: i64,
    pub y: i64,
    pub wheel: i64,
    pub left: bool,
    pub right: bool,
    pub middle: bool,
}

pub fn mouse() -> Result<MouseState, i32> {
    let text = mouse_state()?;
    let mut m = MouseState::default();
    for part in text.split(' ') {
        if let Some(v) = part.strip_prefix("x=") {
            m.x = v.parse().unwrap_or(0);
        } else if let Some(v) = part.strip_prefix("y=") {
            m.y = v.parse().unwrap_or(0);
        } else if let Some(v) = part.strip_prefix("wheel=") {
            m.wheel = v.parse().unwrap_or(0);
        } else if let Some(v) = part.strip_prefix("left=") {
            m.left = v == "1";
        } else if let Some(v) = part.strip_prefix("right=") {
            m.right = v == "1";
        } else if let Some(v) = part.strip_prefix("middle=") {
            m.middle = v == "1";
        }
    }
    Ok(m)
}

pub fn keyboard_type() -> Result<String, i32> {
    call_str(keyboard_space()?, "state", &[])
}
