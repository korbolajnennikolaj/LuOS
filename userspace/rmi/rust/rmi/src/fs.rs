// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

use crate::{Space, Value, MAX_RET};
use alloc::string::String;
use alloc::vec::Vec;
use alloc::string::ToString;
use core::sync::atomic::AtomicU64;

pub const O_RDONLY: i64 = 0;
pub const O_WRONLY: i64 = 1;
pub const O_RDWR: i64 = 2;
pub const O_CREAT: i64 = 0o100;
pub const O_EXCL: i64 = 0o200;
pub const O_TRUNC: i64 = 0o1000;
pub const O_APPEND: i64 = 0o2000;
pub const O_DIRECTORY: i64 = 0o200000;

pub const SEEK_SET: i64 = 0;
pub const SEEK_CUR: i64 = 1;
pub const SEEK_END: i64 = 2;

fn fs_space() -> Result<Space, i32> {
    static SP: AtomicU64 = AtomicU64::new(0);
    crate::space_cache(&SP, "fs")
}

#[derive(Clone, Copy)]
pub struct OpenOptions {
    flags: i64,
    mode: i64,
}

impl OpenOptions {
    pub const fn new() -> Self {
        OpenOptions { flags: O_RDONLY, mode: 0o644 }
    }

    pub fn read(mut self) -> Self {
        self.flags = (self.flags & !3) | O_RDONLY;
        self
    }

    pub fn write(mut self) -> Self {
        self.flags = (self.flags & !3) | O_WRONLY;
        self
    }

    pub fn read_write(mut self) -> Self {
        self.flags = (self.flags & !3) | O_RDWR;
        self
    }

    pub fn create(mut self) -> Self {
        self.flags |= O_CREAT;
        self
    }

    pub fn append(mut self) -> Self {
        self.flags |= O_APPEND;
        self
    }

    pub fn truncate(mut self) -> Self {
        self.flags |= O_TRUNC;
        self
    }

    pub fn mode(mut self, mode: i64) -> Self {
        self.mode = mode;
        self
    }

    pub fn open(&self, path: &str) -> Result<File, i32> {
        File::open_with(path, self.flags, self.mode)
    }
}

pub struct File {
    fd: i32,
}

impl File {
    pub fn open(path: &str) -> Result<File, i32> {
        File::open_with(path, O_RDONLY, 0o644)
    }

    pub fn create(path: &str) -> Result<File, i32> {
        File::open_with(path, O_WRONLY | O_CREAT | O_TRUNC, 0o644)
    }

    pub fn open_with(path: &str, flags: i64, mode: i64) -> Result<File, i32> {
        let sp = fs_space()?;
        let mut out = [Value::Nil; MAX_RET];
        let n = sp.call(
            "open",
            &[Value::Str(path.as_bytes()), Value::Int(flags), Value::Int(mode)],
            &mut out,
        )?;
        if n == 0 {
            return Err(crate::ERR_PROTO);
        }
        let fd = out[0].as_int().unwrap_or(-1);
        if fd < 0 {
            return Err(crate::ERR_IO);
        }
        Ok(File { fd: fd as i32 })
    }

    pub fn read(&self, buf: &mut [u8]) -> Result<usize, i32> {
        let sp = fs_space()?;
        let mut total = 0;
        while total < buf.len() {
            let want = (buf.len() - total).min(60000);
            let mut out = [Value::Nil; MAX_RET];
            let n = sp.call(
                "read",
                &[Value::Int(self.fd as i64), Value::Int(want as i64)],
                &mut out,
            )?;
            if n == 0 {
                break;
            }
            match out[0] {
                Value::Bytes(data) => {
                    let len = data.len().min(want);
                    buf[total..total + len].copy_from_slice(&data[..len]);
                    if len == 0 {
                        break;
                    }
                    total += len;
                }
                _ => break,
            }
        }
        Ok(total)
    }

    pub fn write(&self, buf: &[u8]) -> Result<usize, i32> {
        let sp = fs_space()?;
        let mut out = [Value::Nil; MAX_RET];
        let n = sp.call("write", &[Value::Int(self.fd as i64), Value::Bytes(buf)], &mut out)?;
        let done = if n > 0 { out[0].as_int().unwrap_or(0) } else { 0 };
        Ok(done as usize)
    }

    pub fn seek(&self, off: i64, whence: i64) -> Result<i64, i32> {
        let sp = fs_space()?;
        let mut out = [Value::Nil; MAX_RET];
        let n = sp.call(
            "lseek",
            &[Value::Int(self.fd as i64), Value::Int(off), Value::Int(whence)],
            &mut out,
        )?;
        Ok(if n > 0 { out[0].as_int().unwrap_or(0) } else { 0 })
    }

    pub fn read_to_end(&self) -> Result<Vec<u8>, i32> {
        let mut out = Vec::new();
        let mut buf = [0u8; 8192];
        loop {
            let n = self.read(&mut buf)?;
            if n == 0 {
                break;
            }
            out.extend_from_slice(&buf[..n]);
        }
        Ok(out)
    }

    pub fn read_to_string(&self) -> Result<String, i32> {
        let bytes = self.read_to_end()?;
        String::from_utf8(bytes).map_err(|_| crate::ERR_PROTO)
    }

    pub fn close(mut self) -> Result<(), i32> {
        let sp = fs_space()?;
        let mut out = [Value::Nil; MAX_RET];
        let fd = self.fd;
        self.fd = -1;
        sp.call("close", &[Value::Int(fd as i64)], &mut out).map(|_| ())
    }

    pub fn fd(&self) -> i32 {
        self.fd
    }
}

impl Drop for File {
    fn drop(&mut self) {
        if self.fd < 0 {
            return;
        }
        let _ = fs_space().map(|sp| {
            let mut out = [Value::Nil; MAX_RET];
            let _ = sp.call("close", &[Value::Int(self.fd as i64)], &mut out);
        });
    }
}

pub fn read(path: &str) -> Result<Vec<u8>, i32> {
    File::open(path)?.read_to_end()
}

pub fn read_to_string(path: &str) -> Result<String, i32> {
    File::open(path)?.read_to_string()
}

pub fn write(path: &str, data: &[u8]) -> Result<usize, i32> {
    File::create(path)?.write(data)
}

pub fn remove_file(path: &str) -> Result<(), i32> {
    let sp = fs_space()?;
    let mut out = [Value::Nil; MAX_RET];
    sp.call("unlink", &[Value::Str(path.as_bytes())], &mut out).map(|_| ())
}

pub fn remove_dir(path: &str) -> Result<(), i32> {
    let sp = fs_space()?;
    let mut out = [Value::Nil; MAX_RET];
    sp.call("rmdir", &[Value::Str(path.as_bytes())], &mut out).map(|_| ())
}

pub fn create_dir(path: &str) -> Result<(), i32> {
    let sp = fs_space()?;
    let mut out = [Value::Nil; MAX_RET];
    sp.call("mkdir", &[Value::Str(path.as_bytes())], &mut out).map(|_| ())
}

pub fn rename(from: &str, to: &str) -> Result<(), i32> {
    let sp = fs_space()?;
    let mut out = [Value::Nil; MAX_RET];
    sp.call("rename", &[Value::Str(from.as_bytes()), Value::Str(to.as_bytes())], &mut out)
        .map(|_| ())
}

pub fn read_dir(path: &str) -> Result<Vec<String>, i32> {
    let sp = fs_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("list", &[Value::Str(path.as_bytes())], &mut out)?;
    if n == 0 {
        return Ok(Vec::new());
    }
    let text = match out[0] {
        Value::Str(bytes) => String::from_utf8_lossy(bytes).into_owned(),
        _ => return Ok(Vec::new()),
    };
    Ok(text.split('\n').filter(|s| !s.is_empty()).map(|s| s.to_string()).collect())
}

pub fn metadata(path: &str) -> Result<String, i32> {
    let sp = fs_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("stat", &[Value::Str(path.as_bytes())], &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    match out[0] {
        Value::Str(bytes) => String::from_utf8(bytes.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Err(crate::ERR_PROTO),
    }
}

pub fn current_dir() -> Result<String, i32> {
    let sp = fs_space()?;
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.call("getcwd", &[], &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    match out[0] {
        Value::Str(bytes) => String::from_utf8(bytes.to_vec()).map_err(|_| crate::ERR_PROTO),
        _ => Err(crate::ERR_PROTO),
    }
}

impl File {
    pub fn read_exact(&self, buf: &mut [u8]) -> Result<(), i32> {
        let mut done = 0;
        while done < buf.len() {
            let n = self.read(&mut buf[done..])?;
            if n == 0 {
                return Err(crate::ERR_IO);
            }
            done += n;
        }
        Ok(())
    }

    pub fn set_len(&self, len: u64) -> Result<(), i32> {
        let sp = fs_space()?;
        sp.call(
            "ftruncate",
            &[Value::Int(self.fd as i64), Value::Int(len as i64)],
            &mut [Value::Nil; MAX_RET],
        )
        .map(|_| ())
    }

    pub fn sync_all(&self) -> Result<(), i32> {
        Ok(())
    }

    pub fn try_seek(&self, pos: i64) -> Result<i64, i32> {
        self.seek(pos, SEEK_SET)
    }
}

pub fn copy(from: &str, to: &str) -> Result<u64, i32> {
    let src = File::open(from)?;
    let dst = File::create(to)?;
    let mut buf = [0u8; 8192];
    let mut total = 0u64;
    loop {
        let n = src.read(&mut buf)?;
        if n == 0 {
            break;
        }
        dst.write(&buf[..n])?;
        total += n as u64;
    }
    Ok(total)
}

pub fn create_dir_all(path: &str) -> Result<(), i32> {
    let mut part = String::new();
    for comp in path.split('/') {
        if comp.is_empty() {
            part.push('/');
            continue;
        }
        if !part.ends_with('/') {
            part.push('/');
        }
        part.push_str(comp);
        let _ = create_dir(&part);
    }
    Ok(())
}

pub struct ReadDir {
    entries: Vec<String>,
    pos: usize,
}

impl ReadDir {
    pub fn new(path: &str) -> Result<ReadDir, i32> {
        Ok(ReadDir { entries: read_dir(path)?, pos: 0 })
    }
}

impl Iterator for ReadDir {
    type Item = String;

    fn next(&mut self) -> Option<String> {
        if self.pos < self.entries.len() {
            let s = self.entries[self.pos].clone();
            self.pos += 1;
            Some(s)
        } else {
            None
        }
    }
}
