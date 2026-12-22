// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

//! Processes: the kernel `process` space in the shape of `std::process`.
//!
//! A servant starts programs with [`Command`] or [`spawn`], waits for the
//! returned [`Child`] and reads its [`ExitStatus`]:
//!
//! ```no_run
//! fn main() -> Result<(), i32> {
//!     let status = rmi::Command::new("hello").arg("world").status()?;
//!     println_ok(status.code());
//!     Ok(())
//! }
//! # fn println_ok(_: Option<i32>) {}
//! ```
//!
//! What the kernel space allows shapes this module:
//!
//! * a child is a program file plus its arguments and (optionally) its
//!   environment; there are no pipes or stdio redirection, so
//!   [`Child::wait_with_output`] and [`Command::output`] return the exit
//!   status with empty stdout/stderr;
//! * only the parent of a process may wait for it, kill it or read its
//!   full record with [`info`]; [`list`] and [`current`] work everywhere;
//! * a finished process stays in the table until its parent waits for it
//!   (there is no SIGCHLD), so call `wait`/`try_wait` on every child;
//! * dropping a [`Child`] neither kills nor reaps it, exactly like std.

use crate::{Space, Value, MAX_RET};
use alloc::format;
use alloc::string::{String, ToString};
use alloc::vec::Vec;
use core::fmt;
use core::sync::atomic::AtomicU64;

/// Arguments the kernel accepts behind the program path
/// (`PROC_MAX_ARGS - 2` in src/kernel/proc/process.h: argv[0] is the
/// program path and the array needs its NULL terminator); more are an
/// error instead of being cut.
pub const MAX_ARGS: usize = 62;
/// Environment variables the kernel accepts (`PROC_MAX_ARGS` also bounds
/// `envc` in src/kernel/proc/process.h); more are an error.
pub const MAX_ENV: usize = 64;
/// Largest `args` / `env` blob sent through the doorbell (bytes).
pub const BLOB_MAX: usize = 16 * 1024;
/// Bit the kernel sets in the status of a process that was killed by a
/// signal (`PROC_EXIT_SIGNAL` in src/kernel/proc/process.h); the low
/// bits then hold the signal number instead of an exit code.
pub const EXIT_SIGNAL: i32 = 0x10000;

fn process_space() -> Result<Space, i32> {
    static SP: AtomicU64 = AtomicU64::new(0);
    crate::space_cache(&SP, "process")
}

/// Splits one `key=value key=value` line of the kernel space. A value
/// ends at the next whitespace that starts another `key=` token, so
/// `exe=/a dir/x name=init` keeps the space inside the path.
pub(crate) fn fields(line: &[u8]) -> Vec<(&[u8], &[u8])> {
    let mut out = Vec::new();
    let mut i = 0;
    while i < line.len() {
        while i < line.len() && matches!(line[i], b' ' | b'\t' | b'\n' | b'\r') {
            i += 1;
        }
        let ks = i;
        while i < line.len() && !matches!(line[i], b'=' | b' ' | b'\t' | b'\n' | b'\r') {
            i += 1;
        }
        if i >= line.len() || line[i] != b'=' {
            while i < line.len() && !matches!(line[i], b' ' | b'\t' | b'\n' | b'\r') {
                i += 1;
            }
            continue;
        }
        let key = &line[ks..i];
        i += 1;
        let vs = i;
        let mut ve = line.len();
        if let Some(nl) = line[i..].iter().position(|&c| c == b'\n') {
            ve = i + nl;
        }
        let mut j = i;
        while j < ve {
            if matches!(line[j], b' ' | b'\t') {
                let mut k = j + 1;
                while k < ve && matches!(line[k], b' ' | b'\t') {
                    k += 1;
                }
                let id = k;
                while k < ve && (line[k].is_ascii_alphanumeric() || line[k] == b'_') {
                    k += 1;
                }
                if k > id && k < ve && line[k] == b'=' {
                    ve = j;
                    break;
                }
            }
            j += 1;
        }
        let mut end = ve;
        while end > vs && matches!(line[end - 1], b'\r' | b' ' | b'\t') {
            end -= 1;
        }
        out.push((key, &line[vs..end]));
        i = ve;
    }
    out
}

fn fget<'a>(f: &'a [(&[u8], &[u8])], key: &str) -> Option<&'a [u8]> {
    f.iter().find(|(k, _)| *k == key.as_bytes()).map(|(_, v)| *v)
}

fn fint(f: &[(&[u8], &[u8])], key: &str) -> Option<i64> {
    let v = fget(f, key)?;
    core::str::from_utf8(v).ok()?.trim().parse::<i64>().ok()
}

fn ftext(f: &[(&[u8], &[u8])], key: &str) -> String {
    fget(f, key).map(|v| String::from_utf8_lossy(v).into_owned()).unwrap_or_default()
}

/// One record of the process table (the `pid=.. ppid=.. ...` text of the
/// kernel space). Fields the kernel did not report are `None` / empty.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ProcessInfo {
    pub pid: i32,
    /// pid of the parent, 0 when there is none.
    pub parent: i32,
    pub name: String,
    pub exe: String,
    pub cwd: String,
    /// "rmi" or "linux".
    pub abi: String,
    pub threads: i32,
    /// Scheduler state / priority of the process' main thread when the
    /// kernel reported them in the record, otherwise `None`.
    pub state: Option<i32>,
    pub priority: Option<i32>,
    pub core: Option<i32>,
    /// Stack size in bytes when the kernel reported it.
    pub stack: Option<u64>,
    /// The process exited and waits to be reaped by its parent.
    pub done: bool,
    pub exit_status: Option<i32>,
}

impl ProcessInfo {
    /// Parses one `self` / `info` / `list` line; `None` when it has no pid.
    pub fn parse(line: &str) -> Option<ProcessInfo> {
        let f = fields(line.as_bytes());
        Some(ProcessInfo {
            pid: fint(&f, "pid")? as i32,
            parent: fint(&f, "ppid").unwrap_or(0) as i32,
            name: ftext(&f, "name"),
            exe: ftext(&f, "exe"),
            cwd: ftext(&f, "cwd"),
            abi: ftext(&f, "abi"),
            threads: fint(&f, "threads").unwrap_or(1) as i32,
            state: fint(&f, "state").map(|v| v as i32),
            priority: fint(&f, "prio").map(|v| v as i32),
            core: fint(&f, "core").map(|v| v as i32),
            stack: fint(&f, "stack").map(|v| v as u64),
            done: fint(&f, "done").unwrap_or(0) != 0,
            exit_status: fint(&f, "exit").map(|v| v as i32),
        })
    }
}

/// How a process ended: its exit code, or the signal that killed it.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct ExitStatus(i32);

impl ExitStatus {
    pub const fn from_raw(raw: i32) -> ExitStatus {
        ExitStatus(raw)
    }
    /// The value the kernel reports: the code passed to `exit`, or
    /// [`EXIT_SIGNAL`] plus the signal number when the process was killed.
    pub const fn raw(&self) -> i32 {
        self.0
    }
    /// The exit code, when the process exited normally (`None` when the
    /// process was killed by a signal, see [`ExitStatus::signal`]).
    pub const fn code(&self) -> Option<i32> {
        if self.signaled() {
            None
        } else {
            Some(self.0)
        }
    }
    /// The process was killed by a signal.
    pub const fn signaled(&self) -> bool {
        (self.0 & EXIT_SIGNAL) != 0
    }
    /// The number of the signal that killed the process.
    pub const fn signal(&self) -> Option<i32> {
        if self.signaled() {
            Some(self.0 & !EXIT_SIGNAL)
        } else {
            None
        }
    }
    pub const fn success(&self) -> bool {
        self.0 == 0
    }
}

impl fmt::Display for ExitStatus {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        if self.signaled() {
            write!(f, "signal: {}", self.0 & !EXIT_SIGNAL)
        } else {
            write!(f, "exit status: {}", self.0)
        }
    }
}

/// A running program started by [`Command::spawn`] or [`spawn`].
#[derive(Clone, Copy, Debug)]
pub struct Child {
    pid: i32,
    status: Option<ExitStatus>,
}

impl Child {
    /// The pid of the child.
    pub fn id(&self) -> i32 {
        self.pid
    }
    /// Waits until the child exited and returns its status; a second
    /// call returns the same status.
    pub fn wait(&mut self) -> Result<ExitStatus, i32> {
        if let Some(s) = self.status {
            return Ok(s);
        }
        let s = wait(self.pid)?;
        self.status = Some(s);
        Ok(s)
    }
    /// `Ok(Some(status))` when the child exited (reaping it), `Ok(None)`
    /// while it still runs.
    pub fn try_wait(&mut self) -> Result<Option<ExitStatus>, i32> {
        if let Some(s) = self.status {
            return Ok(Some(s));
        }
        match try_wait(self.pid)? {
            Some(s) => {
                self.status = Some(s);
                Ok(Some(s))
            }
            None => Ok(None),
        }
    }
    /// Kills the child (`Err(ERR_ACCESS)` unless the caller is its
    /// parent). The kernel keeps it until `wait` reaps it.
    pub fn kill(&mut self) -> Result<(), i32> {
        kill(self.pid)
    }
    /// Waits for the child. The kernel space has no pipes, so the output
    /// is always empty and only `status` is meaningful.
    pub fn wait_with_output(mut self) -> Result<Output, i32> {
        let status = self.wait()?;
        Ok(Output { status, stdout: Vec::new(), stderr: Vec::new() })
    }
}

/// The result of [`Command::output`] / [`Child::wait_with_output`].
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Output {
    pub status: ExitStatus,
    pub stdout: Vec<u8>,
    pub stderr: Vec<u8>,
}

fn check_text(s: &str, what: &str) -> Result<(), i32> {
    if s.is_empty() || s.contains('\0') {
        return Err(crate::ERR_INVAL);
    }
    let _ = what;
    Ok(())
}

fn pack(parts: &[String]) -> Result<Vec<u8>, i32> {
    let mut out = Vec::new();
    for p in parts {
        if p.contains('\0') {
            return Err(crate::ERR_INVAL);
        }
        out.extend_from_slice(p.as_bytes());
        out.push(0);
        if out.len() > BLOB_MAX {
            return Err(crate::ERR_TOOBIG);
        }
    }
    Ok(out)
}

/// A program to run, built like `std::process::Command`.
///
/// The kernel does not inherit the parent's environment: a `Command`
/// starts with an empty one and [`Command::env`] / [`Command::envs`]
/// add `KEY=VALUE` pairs that are passed to the child on its stack.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Command {
    program: String,
    args: Vec<String>,
    env: Vec<(String, String)>,
    cwd: Option<String>,
}

impl Command {
    pub fn new<S: AsRef<str>>(program: S) -> Command {
        Command { program: program.as_ref().to_string(), args: Vec::new(), env: Vec::new(), cwd: None }
    }
    pub fn program(&self) -> &str {
        &self.program
    }
    /// The arguments behind the program path (argv[0] is the path).
    pub fn get_args(&self) -> &[String] {
        &self.args
    }
    pub fn get_envs(&self) -> &[(String, String)] {
        &self.env
    }
    /// Sets the child working directory. Relative program paths are resolved
    /// from this directory; the caller's directory is unchanged.
    pub fn current_dir<S: AsRef<str>>(mut self, cwd: S) -> Command {
        self.cwd = Some(cwd.as_ref().to_string());
        self
    }
    pub fn get_current_dir(&self) -> Option<&str> {
        self.cwd.as_deref()
    }
    /// Adds one argument, including an empty argument.
    pub fn arg<S: AsRef<str>>(mut self, arg: S) -> Command {
        self.args.push(arg.as_ref().to_string());
        self
    }
    pub fn args<I: IntoIterator<Item = S>, S: AsRef<str>>(mut self, args: I) -> Command {
        self.args.extend(args.into_iter().map(|a| a.as_ref().to_string()));
        self
    }
    /// Sets one environment variable, replacing an earlier value.
    pub fn env<K: AsRef<str>, V: AsRef<str>>(mut self, key: K, val: V) -> Command {
        let key = key.as_ref().to_string();
        let val = val.as_ref().to_string();
        self.env.retain(|(k, _)| *k != key);
        self.env.push((key, val));
        self
    }
    pub fn envs<I: IntoIterator<Item = (K, V)>, K: AsRef<str>, V: AsRef<str>>(mut self, vars: I) -> Command {
        for (k, v) in vars {
            self = self.env(k, v);
        }
        self
    }
    /// Removes every environment variable set so far.
    pub fn env_clear(mut self) -> Command {
        self.env.clear();
        self
    }
    fn packed(&self) -> Result<(Vec<u8>, Vec<u8>), i32> {
        check_text(&self.program, "program")?;
        if let Some(cwd) = &self.cwd { check_text(cwd, "cwd")?; }
        if self.env.iter().any(|(k, _)| k.is_empty() || k.contains('=') || k.contains('\0')) {
            return Err(crate::ERR_INVAL);
        }
        if self.args.len() > MAX_ARGS {
            return Err(crate::ERR_TOOBIG);
        }
        if self.env.len() > MAX_ENV {
            return Err(crate::ERR_TOOBIG);
        }
        Ok((pack(&self.args)?, pack(&self.env.iter().map(|(k, v)| format!("{k}={v}")).collect::<Vec<_>>())?))
    }
    /// Starts the program and returns its handle.
    pub fn spawn(&self) -> Result<Child, i32> {
        let (args, env) = self.packed()?;
        let sp = process_space()?;
        let mut out = [Value::Nil; MAX_RET];
        let n = sp.call("spawn_options", &[
            Value::Str(self.program.as_bytes()), Value::Bytes(&args),
            Value::Bytes(&env), Value::Str(self.cwd.as_deref().unwrap_or("").as_bytes())
        ], &mut out)?;
        if n == 0 { return Err(crate::ERR_PROTO); }
        let pid = out[0].as_int().unwrap_or(-1);
        if pid <= 0 {
            return Err(crate::ERR_IO);
        }
        Ok(Child { pid: pid as i32, status: None })
    }
    /// Runs the program and waits for it.
    pub fn status(&self) -> Result<ExitStatus, i32> {
        self.spawn()?.wait()
    }
    /// Runs the program, waits for it and returns its (empty) output.
    pub fn output(&self) -> Result<Output, i32> {
        self.spawn()?.wait_with_output()
    }
}

/// Starts `path` with the given arguments (argv[0] is `path`).
pub fn spawn(path: &str, args: &[&str]) -> Result<Child, i32> {
    Command::new(path).args(args.iter().copied()).spawn()
}

fn call_int(sp: Space, name: &str, args: &[Value<'_>]) -> Result<i64, i32> {
    let mut out = [Value::Nil; MAX_RET];
    if sp.call(name, args, &mut out)? == 0 {
        return Err(crate::ERR_PROTO);
    }
    out[0].as_int().ok_or(crate::ERR_PROTO)
}

fn call_text(sp: Space, name: &str, args: &[Value<'_>]) -> Result<String, i32> {
    let mut out = [Value::Nil; MAX_RET];
    if sp.call(name, args, &mut out)? == 0 {
        return Err(crate::ERR_PROTO);
    }
    match out[0] {
        Value::Str(b) | Value::Bytes(b) => Ok(String::from_utf8_lossy(b).into_owned()),
        _ => Err(crate::ERR_PROTO),
    }
}

/// Number of processes in the table.
pub fn count() -> Result<i64, i32> {
    let sp = process_space()?;
    let mut out = [Value::Nil; MAX_RET];
    if sp.get("count", &mut out)? == 0 {
        return Err(crate::ERR_PROTO);
    }
    out[0].as_int().ok_or(crate::ERR_PROTO)
}

/// The pid of the calling process.
pub fn id() -> Result<i32, i32> {
    let sp = process_space()?;
    let mut out = [Value::Nil; MAX_RET];
    if sp.get("pid", &mut out)? == 0 {
        return Err(crate::ERR_PROTO);
    }
    Ok(out[0].as_int().unwrap_or(-1) as i32)
}

/// The full record of the calling process.
pub fn current() -> Result<ProcessInfo, i32> {
    let text = call_text(process_space()?, "self", &[])?;
    ProcessInfo::parse(&text).ok_or(crate::ERR_PROTO)
}

/// Every process in the table. `list` is readable by everybody, so the
/// records carry no name/cwd/state: use [`info`] for a child's record.
/// The kernel answers with one 8 KiB text, so very long tables are cut.
pub fn list() -> Result<Vec<ProcessInfo>, i32> {
    let text = call_text(process_space()?, "list", &[])?;
    Ok(text.lines().filter_map(ProcessInfo::parse).collect())
}

/// The full record of `pid`: the caller must be that process, its parent
/// or the kernel (`ERR_ACCESS` otherwise).
pub fn info(pid: i32) -> Result<ProcessInfo, i32> {
    let text = call_text(process_space()?, "info", &[Value::Int(pid as i64)])?;
    ProcessInfo::parse(&text).ok_or(crate::ERR_PROTO)
}

/// Waits until the child `pid` exited and returns its status.
pub fn wait(pid: i32) -> Result<ExitStatus, i32> {
    Ok(ExitStatus(call_int(process_space()?, "wait", &[Value::Int(pid as i64)])? as i32))
}

/// `Ok(Some(status))` when the child `pid` exited (reaping it),
/// `Ok(None)` while it still runs and `Err(ERR_NOENT)` when the pid is
/// unknown or was already reaped.
pub fn try_wait(pid: i32) -> Result<Option<ExitStatus>, i32> {
    wait_try_result(call_int(process_space()?, "wait_try", &[Value::Int(pid as i64)])?)
}

/// Sorts what the kernel's `wait_try` answered: `-1` while the process
/// still runs, `-2` for an unknown or already reaped pid, anything else
/// is its status (exit codes stay in `0..=255`, so they never collide).
fn wait_try_result(raw: i64) -> Result<Option<ExitStatus>, i32> {
    match raw {
        -1 => Ok(None),
        -2 => Err(crate::ERR_NOENT),
        status => Ok(Some(ExitStatus(status as i32))),
    }
}

/// Kills the process `pid` (the caller must be itself or its parent).
pub fn kill(pid: i32) -> Result<(), i32> {
    call_int(process_space()?, "kill", &[Value::Int(pid as i64)]).map(|_| ())
}

/// Ends the calling process with `code`; it never returns.
pub fn exit(code: i32) -> ! {
    crate::exit(code)
}

#[cfg(test)]
mod tests {
    use super::*;

    const INFO: &str = "pid=7 ppid=1 threads=1 abi=rmi name=mp demo exe=/bin/mp demo cwd=/ done=1 exit=3";

    #[test]
    fn parses_record_with_spaces_in_values() {
        let p = ProcessInfo::parse(INFO).unwrap();
        assert_eq!(p.pid, 7);
        assert_eq!(p.parent, 1);
        assert_eq!(p.name, "mp demo");
        assert_eq!(p.exe, "/bin/mp demo");
        assert_eq!(p.cwd, "/");
        assert!(p.done);
        assert_eq!(p.exit_status, Some(3));
        assert_eq!(p.state, None);
    }

    #[test]
    fn parses_list_line() {
        let p = ProcessInfo::parse("pid=2 ppid=1 threads=1 abi=rmi exe=/hello\n").unwrap();
        assert_eq!((p.pid, p.done), (2, false));
        assert_eq!(p.exe, "/hello");
        assert!(ProcessInfo::parse("garbage").is_none());
    }

    #[test]
    fn wait_try_answers() {
        assert_eq!(wait_try_result(-1), Ok(None));
        assert_eq!(wait_try_result(-2), Err(crate::ERR_NOENT));
        assert_eq!(wait_try_result(0), Ok(Some(ExitStatus::from_raw(0))));
        assert_eq!(wait_try_result(7), Ok(Some(ExitStatus::from_raw(7))));
        assert_eq!(wait_try_result(0x10009), Ok(Some(ExitStatus::from_raw(EXIT_SIGNAL | 9))));
    }

    #[test]
    fn exit_status() {
        let s = ExitStatus::from_raw(3);
        assert_eq!(s.code(), Some(3));
        assert!(!s.success());
        assert!(ExitStatus::from_raw(0).success());
        assert_eq!(s.to_string(), "exit status: 3");
    }

    #[test]
    fn signaled_status_has_no_code() {
        let s = ExitStatus::from_raw(EXIT_SIGNAL | 9);
        assert!(s.signaled());
        assert_eq!(s.signal(), Some(9));
        assert_eq!(s.code(), None);
        assert_eq!(s.raw(), 0x10009);
        assert_eq!(s.to_string(), "signal: 9");
        assert!(!ExitStatus::from_raw(3).signaled());
        assert_eq!(ExitStatus::from_raw(3).signal(), None);
    }

    #[test]
    fn command_builder() {
        let c = Command::new("hello").arg("a").args(["b", "c"]).env("A", "1").env("A", "2").env("B", "x");
        assert_eq!(c.get_args(), ["a", "b", "c"]);
        assert_eq!(c.get_envs(), [("A".into(), "2".into()), ("B".into(), "x".into())]);
        assert_eq!(c.clone().env_clear().get_envs(), &[]);
        assert!(c.packed().is_ok());
        assert_eq!(c.packed().unwrap().0, b"a\0b\0c\0");
        assert_eq!(c.packed().unwrap().1, b"A=2\0B=x\0");
    }

    #[test]
    fn command_cwd_and_empty_args() {
        let c = Command::new("program").arg("").arg("a b").current_dir("/work");
        assert_eq!(c.get_current_dir(), Some("/work"));
        assert_eq!(c.packed().unwrap().0, b"\0a b\0");
        assert_eq!(Command::new("x").current_dir("bad\0cwd").packed().unwrap_err(), crate::ERR_INVAL);
        assert_eq!(Command::new("x").env("A=B", "v").packed().unwrap_err(), crate::ERR_INVAL);
    }

    #[test]
    fn command_rejects_bad_input() {
        assert_eq!(Command::new("x").arg("a\0b").spawn_err(), crate::ERR_INVAL);
        assert_eq!(Command::new("").packed().unwrap_err(), crate::ERR_INVAL);
        let many: Vec<String> = (0..MAX_ARGS).map(|i| i.to_string()).collect();
        assert!(Command::new("x").args(many).packed().is_ok());
        let too_many: Vec<String> = (0..=MAX_ARGS).map(|i| i.to_string()).collect();
        assert_eq!(Command::new("x").args(too_many).packed().unwrap_err(), crate::ERR_TOOBIG);
        let env: Vec<(String, String)> = (0..=MAX_ENV).map(|i| (i.to_string(), i.to_string())).collect();
        assert_eq!(Command::new("x").envs(env).packed().unwrap_err(), crate::ERR_TOOBIG);
    }

    impl Command {
        fn spawn_err(&self) -> i32 {
            self.packed().unwrap_err()
        }
    }
}
