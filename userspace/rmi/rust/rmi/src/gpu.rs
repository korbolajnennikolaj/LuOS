// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

use crate::{Space, Value, MAX_RET};
use alloc::string::String;
use alloc::vec::Vec;
use alloc::string::ToString;
use core::sync::atomic::AtomicU64;

pub const API_OPENGL: i64 = 1;
pub const API_OPENGL_ES: i64 = 2;
pub const API_VULKAN: i64 = 3;

fn gpu_space() -> Result<Space, i32> {
    static SP: AtomicU64 = AtomicU64::new(0);
    crate::space_cache(&SP, "gpu")
}

#[derive(Clone, Debug)]
pub enum Arg {
    Int(i64),
    Float(f32),
    Double(f64),
    Bytes(Vec<u8>),
    Out(u32),
    Null,
}

impl Arg {
    pub fn encode(&self, out: &mut Vec<u8>) {
        match self {
            Arg::Int(v) => {
                out.push(0);
                out.extend_from_slice(&v.to_le_bytes());
            }
            Arg::Float(v) => {
                out.push(1);
                out.extend_from_slice(&v.to_bits().to_le_bytes());
            }
            Arg::Double(v) => {
                out.push(2);
                out.extend_from_slice(&v.to_bits().to_le_bytes());
            }
            Arg::Bytes(b) => {
                out.push(3);
                out.extend_from_slice(&(b.len() as u32).to_le_bytes());
                out.extend_from_slice(b);
            }
            Arg::Out(n) => {
                out.push(4);
                out.extend_from_slice(&n.to_le_bytes());
            }
            Arg::Null => out.push(5),
        }
    }
}

pub fn encode_args(args: &[Arg]) -> Vec<u8> {
    let mut out = Vec::new();
    for a in args {
        a.encode(&mut out);
    }
    out
}

pub struct Client {
    pub id: i32,
    pub api: i64,
    space: Space,
}

fn result_vec(out: &[Value<'static>; MAX_RET], n: usize) -> Vec<u8> {
    if n == 0 {
        return Vec::new();
    }
    match out[0] {
        Value::Bytes(b) => b.to_vec(),
        Value::Int(v) => v.to_le_bytes().to_vec(),
        _ => Vec::new(),
    }
}

fn cstr(bytes: &[u8]) -> String {
    let n = bytes.iter().position(|&c| c == 0).unwrap_or(bytes.len());
    String::from_utf8_lossy(&bytes[..n]).into_owned()
}

impl Client {
    pub fn open(dev: i32, api: i64) -> Result<Client, i32> {
        let sp = gpu_space()?;
        let mut out = [Value::Nil; MAX_RET];
        let n = sp.call("client_open", &[Value::Int(dev as i64), Value::Int(api)], &mut out)?;
        if n == 0 {
            return Err(crate::ERR_PROTO);
        }
        let id = out[0].as_int().unwrap_or(-1);
        if id < 0 {
            return Err(crate::ERR_IO);
        }
        Ok(Client { id: id as i32, api, space: sp })
    }

    pub fn close(self) -> Result<(), i32> {
        self.space
            .call("client_close", &[Value::Int(self.id as i64)], &mut [Value::Nil; MAX_RET])
            .map(|_| ())
    }

    pub fn call_gl(&self, name: &str, args: &[Arg]) -> Result<Vec<u8>, i32> {
        let enc = encode_args(args);
        let mut out = [Value::Nil; MAX_RET];
        let n = self.space.call(
            "call_gl",
            &[Value::Int(self.id as i64), Value::Str(name.as_bytes()), Value::Bytes(&enc)],
            &mut out,
        )?;
        Ok(result_vec(&out, n))
    }

    pub fn call_gl_int(&self, name: &str, args: &[Arg]) -> Result<i64, i32> {
        let enc = encode_args(args);
        let mut out = [Value::Nil; MAX_RET];
        let n = self.space.call(
            "call_gl_int",
            &[Value::Int(self.id as i64), Value::Str(name.as_bytes()), Value::Bytes(&enc)],
            &mut out,
        )?;
        if n == 0 {
            return Err(crate::ERR_PROTO);
        }
        Ok(out[0].as_int().unwrap_or(0))
    }

    pub fn call_vk(&self, name: &str, args: &[Arg]) -> Result<Vec<u8>, i32> {
        let enc = encode_args(args);
        let mut out = [Value::Nil; MAX_RET];
        let n = self.space.call(
            "call_vk",
            &[Value::Int(self.id as i64), Value::Str(name.as_bytes()), Value::Bytes(&enc)],
            &mut out,
        )?;
        Ok(result_vec(&out, n))
    }

    pub fn call_vk_raw(&self, name: &str, args: &[u8], payload: &[u8], result_cap: u16) -> Result<Vec<u8>, i32> {
        let mut out = [Value::Nil; MAX_RET];
        let n = self.space.call(
            "call_vk_raw",
            &[
                Value::Int(self.id as i64),
                Value::Str(name.as_bytes()),
                Value::Bytes(args),
                Value::Bytes(payload),
                Value::Int(result_cap as i64),
            ],
            &mut out,
        )?;
        Ok(result_vec(&out, n))
    }

    pub fn batch_begin(&self) -> Result<(), i32> {
        self.space
            .call("batch_begin", &[Value::Int(self.id as i64)], &mut [Value::Nil; MAX_RET])
            .map(|_| ())
    }

    pub fn batch_gl(&self, name: &str, args: &[Arg]) -> Result<(), i32> {
        let enc = encode_args(args);
        self.space
            .call(
                "batch_gl",
                &[Value::Int(self.id as i64), Value::Str(name.as_bytes()), Value::Bytes(&enc)],
                &mut [Value::Nil; MAX_RET],
            )
            .map(|_| ())
    }

    pub fn batch_vk(&self, name: &str, args: &[Arg]) -> Result<(), i32> {
        let enc = encode_args(args);
        self.space
            .call(
                "batch_vk",
                &[Value::Int(self.id as i64), Value::Str(name.as_bytes()), Value::Bytes(&enc)],
                &mut [Value::Nil; MAX_RET],
            )
            .map(|_| ())
    }

    pub fn batch_flush(&self, timeout_ms: u32) -> Result<(), i32> {
        self.space
            .call(
                "batch_flush",
                &[Value::Int(self.id as i64), Value::Int(timeout_ms as i64)],
                &mut [Value::Nil; MAX_RET],
            )
            .map(|_| ())
    }

    pub fn batch_result(&self, index: u16) -> Result<Vec<u8>, i32> {
        let mut out = [Value::Nil; MAX_RET];
        let n = self.space.call(
            "batch_result",
            &[Value::Int(self.id as i64), Value::Int(index as i64)],
            &mut out,
        )?;
        Ok(result_vec(&out, n))
    }

    pub fn gl_commands(&self) -> Result<Vec<String>, i32> {
        command_list(&self.space, "gl_commands")
    }

    pub fn vk_commands(&self) -> Result<Vec<String>, i32> {
        command_list(&self.space, "vk_commands")
    }

    pub fn gl_sig(&self, name: &str) -> Result<String, i32> {
        sig_text(&self.space, "gl_sig", name)
    }

    pub fn vk_sig(&self, name: &str) -> Result<String, i32> {
        sig_text(&self.space, "vk_sig", name)
    }

    pub fn api_info(&self) -> Result<String, i32> {
        let mut out = [Value::Nil; MAX_RET];
        let n = self.space.call("api_info", &[], &mut out)?;
        if n == 0 {
            return Err(crate::ERR_PROTO);
        }
        match out[0] {
            Value::Str(b) => String::from_utf8(b.to_vec()).map_err(|_| crate::ERR_PROTO),
            _ => Err(crate::ERR_PROTO),
        }
    }

    pub fn clear_color(&self, r: f32, g: f32, b: f32, a: f32) -> Result<(), i32> {
        self.call_gl("glClearColor", &[Arg::Float(r), Arg::Float(g), Arg::Float(b), Arg::Float(a)])
            .map(|_| ())
    }

    pub fn clear(&self, mask: i64) -> Result<(), i32> {
        self.call_gl("glClear", &[Arg::Int(mask)]).map(|_| ())
    }

    pub fn viewport(&self, x: i64, y: i64, w: i64, h: i64) -> Result<(), i32> {
        self.call_gl("glViewport", &[Arg::Int(x), Arg::Int(y), Arg::Int(w), Arg::Int(h)])
            .map(|_| ())
    }

    pub fn enable(&self, cap: i64) -> Result<(), i32> {
        self.call_gl("glEnable", &[Arg::Int(cap)]).map(|_| ())
    }

    pub fn disable(&self, cap: i64) -> Result<(), i32> {
        self.call_gl("glDisable", &[Arg::Int(cap)]).map(|_| ())
    }

    pub fn draw_arrays(&self, mode: i64, first: i64, count: i64) -> Result<(), i32> {
        self.call_gl("glDrawArrays", &[Arg::Int(mode), Arg::Int(first), Arg::Int(count)])
            .map(|_| ())
    }

    pub fn draw_elements(&self, mode: i64, count: i64, ty: i64, offset: i64) -> Result<(), i32> {
        self.call_gl(
            "glDrawElements",
            &[Arg::Int(mode), Arg::Int(count), Arg::Int(ty), Arg::Int(offset)],
        )
        .map(|_| ())
    }

    pub fn get_error(&self) -> Result<i64, i32> {
        self.call_gl_int("glGetError", &[])
    }

    pub fn get_string(&self, name: i64) -> Result<String, i32> {
        let bytes = self.call_gl("glGetString", &[Arg::Int(name), Arg::Out(1024)])?;
        Ok(cstr(&bytes))
    }

    /// Reads RGBA pixels from the current framebuffer.  This pairs
    /// glReadPixels with the kernel's MESA_PIX staging copy; a plain
    /// `call_gl("glReadPixels", ...)` only fills the host staging buffer.
    pub fn read_pixels(&self, x: i64, y: i64, width: i64, height: i64) -> Result<Vec<u8>, i32> {
        let mut out = [Value::Nil; MAX_RET];
        let n = self.space.call(
            "read_pixels",
            &[Value::Int(self.id as i64), Value::Int(x), Value::Int(y), Value::Int(width), Value::Int(height)],
            &mut out,
        )?;
        match out[0] {
            Value::Bytes(b) if n > 0 => Ok(b.to_vec()),
            _ => Err(crate::ERR_PROTO),
        }
    }

    pub fn gen_buffers(&self, count: i64) -> Result<Vec<u32>, i32> {
        let bytes = self.call_gl(
            "glGenBuffers",
            &[Arg::Int(count), Arg::Out((count.max(1) as u32) * 4)],
        )?;
        let mut out = Vec::new();
        for i in 0..(bytes.len() / 4) {
            out.push(u32::from_le_bytes(bytes[i * 4..i * 4 + 4].try_into().unwrap_or([0; 4])));
        }
        Ok(out)
    }

    pub fn bind_buffer(&self, target: i64, buffer: u32) -> Result<(), i32> {
        self.call_gl("glBindBuffer", &[Arg::Int(target), Arg::Int(buffer as i64)])
            .map(|_| ())
    }

    pub fn buffer_data(&self, target: i64, data: Option<&[u8]>, usage: i64) -> Result<(), i32> {
        let (size, ptr) = match data {
            Some(d) => (d.len() as i64, Arg::Bytes(d.to_vec())),
            None => (0, Arg::Null),
        };
        self.call_gl("glBufferData", &[Arg::Int(target), Arg::Int(size), ptr, Arg::Int(usage)])
            .map(|_| ())
    }

    pub fn vertex_attrib_pointer(
        &self,
        index: i64,
        size: i64,
        ty: i64,
        normalized: bool,
        stride: i64,
        offset: i64,
    ) -> Result<(), i32> {
        self.call_gl(
            "glVertexAttribPointer",
            &[
                Arg::Int(index),
                Arg::Int(size),
                Arg::Int(ty),
                Arg::Int(normalized as i64),
                Arg::Int(stride),
                Arg::Int(offset),
            ],
        )
        .map(|_| ())
    }

    pub fn enable_vertex_attrib_array(&self, index: i64) -> Result<(), i32> {
        self.call_gl("glEnableVertexAttribArray", &[Arg::Int(index)])
            .map(|_| ())
    }

    pub fn flush(&self) -> Result<(), i32> {
        self.call_gl("glFlush", &[]).map(|_| ())
    }

    pub fn finish(&self) -> Result<(), i32> {
        self.call_gl("glFinish", &[]).map(|_| ())
    }
}

fn command_list(sp: &Space, op: &str) -> Result<Vec<String>, i32> {
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call(op, &[], &mut out)?;
    if n == 0 {
        return Ok(Vec::new());
    }
    match out[0] {
        Value::Str(b) => {
            let text = String::from_utf8(b.to_vec()).map_err(|_| crate::ERR_PROTO)?;
            Ok(text.split('\n').filter(|s| !s.is_empty()).map(|s| s.to_string()).collect())
        }
        _ => Ok(Vec::new()),
    }
}

fn sig_text(sp: &Space, op: &str, name: &str) -> Result<String, i32> {
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call(op, &[Value::Str(name.as_bytes())], &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    match out[0] {
        Value::Str(b) => String::from_utf8(b.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Err(crate::ERR_PROTO),
    }
}

pub fn devices() -> Result<String, i32> {
    let sp = gpu_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("devices", &[], &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    match out[0] {
        Value::Str(b) => String::from_utf8(b.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Err(crate::ERR_PROTO),
    }
}

pub fn monitors() -> Result<String, i32> {
    let sp = gpu_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("monitors", &[], &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    match out[0] {
        Value::Str(b) => String::from_utf8(b.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Err(crate::ERR_PROTO),
    }
}
