// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

use crate::console::{Console, Stdout};
use crate::fs::File;

pub trait Read {
    fn read(&mut self, buf: &mut [u8]) -> Result<usize, i32>;

    fn read_to_end(&mut self) -> Result<alloc::vec::Vec<u8>, i32> {
        let mut out = alloc::vec::Vec::new();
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

    fn read_to_string(&mut self) -> Result<alloc::string::String, i32> {
        let bytes = self.read_to_end()?;
        alloc::string::String::from_utf8(bytes).map_err(|_| crate::ERR_PROTO)
    }
}

pub trait Write {
    fn write(&mut self, buf: &[u8]) -> Result<usize, i32>;

    fn write_all(&mut self, mut buf: &[u8]) -> Result<(), i32> {
        while !buf.is_empty() {
            let n = self.write(buf)?;
            if n == 0 {
                return Err(crate::ERR_IO);
            }
            buf = &buf[n..];
        }
        Ok(())
    }

    fn flush(&mut self) -> Result<(), i32> {
        Ok(())
    }
}

impl Read for File {
    fn read(&mut self, buf: &mut [u8]) -> Result<usize, i32> {
        File::read(self, buf)
    }
}

impl Write for File {
    fn write(&mut self, buf: &[u8]) -> Result<usize, i32> {
        File::write(self, buf)
    }
}

impl Write for Console {
    fn write(&mut self, buf: &[u8]) -> Result<usize, i32> {
        let s = core::str::from_utf8(buf).map_err(|_| crate::ERR_INVAL)?;
        Console::write(self, s)?;
        Ok(buf.len())
    }
}

impl Write for Stdout {
    fn write(&mut self, buf: &[u8]) -> Result<usize, i32> {
        let s = core::str::from_utf8(buf).map_err(|_| crate::ERR_INVAL)?;
        Console.write(s)?;
        Ok(buf.len())
    }
}

pub fn stdout() -> Stdout {
    Stdout
}

pub trait Seek {
    fn seek(&mut self, pos: i64) -> Result<i64, i32>;
}

impl Read for &[u8] {
    fn read(&mut self, buf: &mut [u8]) -> Result<usize, i32> {
        let n = self.len().min(buf.len());
        buf[..n].copy_from_slice(&self[..n]);
        *self = &self[n..];
        Ok(n)
    }
}

impl Write for alloc::vec::Vec<u8> {
    fn write(&mut self, buf: &[u8]) -> Result<usize, i32> {
        self.extend_from_slice(buf);
        Ok(buf.len())
    }
}

pub struct Cursor {
    inner: alloc::vec::Vec<u8>,
    pos: usize,
}

impl Cursor {
    pub fn new(inner: alloc::vec::Vec<u8>) -> Self {
        Cursor { inner, pos: 0 }
    }

    pub fn into_inner(self) -> alloc::vec::Vec<u8> {
        self.inner
    }

    pub fn position(&self) -> usize {
        self.pos
    }

    pub fn set_position(&mut self, pos: usize) {
        self.pos = pos;
    }

    pub fn get_ref(&self) -> &[u8] {
        &self.inner
    }
}

impl Read for Cursor {
    fn read(&mut self, buf: &mut [u8]) -> Result<usize, i32> {
        let avail = self.inner.len().saturating_sub(self.pos);
        let n = avail.min(buf.len());
        buf[..n].copy_from_slice(&self.inner[self.pos..self.pos + n]);
        self.pos += n;
        Ok(n)
    }
}

impl Write for Cursor {
    fn write(&mut self, buf: &[u8]) -> Result<usize, i32> {
        if self.pos + buf.len() > self.inner.len() {
            self.inner.resize(self.pos + buf.len(), 0);
        }
        self.inner[self.pos..self.pos + buf.len()].copy_from_slice(buf);
        self.pos += buf.len();
        Ok(buf.len())
    }
}

impl Seek for Cursor {
    fn seek(&mut self, pos: i64) -> Result<i64, i32> {
        if pos < 0 {
            return Err(crate::ERR_INVAL);
        }
        self.pos = pos as usize;
        Ok(pos)
    }
}

pub fn copy<R: Read + ?Sized, W: Write + ?Sized>(reader: &mut R, writer: &mut W) -> Result<u64, i32> {
    let mut buf = [0u8; 8192];
    let mut total = 0u64;
    loop {
        let n = reader.read(&mut buf)?;
        if n == 0 {
            break;
        }
        writer.write_all(&buf[..n])?;
        total += n as u64;
    }
    Ok(total)
}

pub struct Sink;

impl Write for Sink {
    fn write(&mut self, buf: &[u8]) -> Result<usize, i32> {
        Ok(buf.len())
    }
}

pub struct Empty;

impl Read for Empty {
    fn read(&mut self, _buf: &mut [u8]) -> Result<usize, i32> {
        Ok(0)
    }
}

pub fn sink() -> Sink {
    Sink
}

pub fn empty() -> Empty {
    Empty
}

impl Seek for File {
    fn seek(&mut self, pos: i64) -> Result<i64, i32> {
        File::seek(self, pos, crate::fs::SEEK_SET)
    }
}
