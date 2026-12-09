// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

//! The kernel `scheduler` space: CPU load and per-task statistics.
//!
//! `tasks` / `cores` / `ticks` are plain counters, [`snapshot_tasks`]
//! returns one [`TaskInfo`] per task and [`core_stats`] the load of one
//! CPU core. The kernel answers with `key=value` texts which this module
//! parses; [`snapshot`] and [`core_info`] hand out the raw text.
//! [`yield_now`] gives the CPU to the scheduler.

use crate::{Space, Value, MAX_RET};
use alloc::string::String;
use alloc::vec::Vec;
use core::sync::atomic::AtomicU64;

fn scheduler_space() -> Result<Space, i32> {
    static SP: AtomicU64 = AtomicU64::new(0);
    crate::space_cache(&SP, "scheduler")
}

fn get_int(sp: Space, name: &str) -> Result<i64, i32> {
    let mut out = [Value::Nil; MAX_RET];
    let n = sp.get(name, &mut out)?;
    if n == 0 {
        return Err(crate::ERR_PROTO);
    }
    Ok(out[0].as_int().unwrap_or(0))
}

fn get_text(sp: Space, name: &str, args: &[Value<'_>]) -> Result<String, i32> {
    let mut out = [Value::Nil; MAX_RET];
    if sp.call(name, args, &mut out)? == 0 {
        return Err(crate::ERR_PROTO);
    }
    match out[0] {
        Value::Str(b) | Value::Bytes(b) => Ok(String::from_utf8_lossy(b).into_owned()),
        _ => Err(crate::ERR_PROTO),
    }
}

fn field(line: &[(&[u8], &[u8])], key: &str) -> Option<i64> {
    let v = line.iter().find(|(k, _)| *k == key.as_bytes()).map(|(_, v)| *v)?;
    core::str::from_utf8(v).ok()?.parse::<i64>().ok()
}

/// One scheduler task (thread) of the kernel.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct TaskInfo {
    pub tid: u32,
    pub name: String,
    /// Scheduler state number (the kernel's `TASK_*` value).
    pub state: i32,
    pub priority: i32,
    /// Core the task ran on last, `-1` when it has not run yet.
    pub core: i32,
    pub run_ticks: u64,
    pub switches: u64,
}

impl TaskInfo {
    /// Parses one `tid=.. name=.. ...` line of `snapshot`.
    pub fn parse(line: &str) -> Option<TaskInfo> {
        let f = crate::process::fields(line.as_bytes());
        let text = |k: &str| String::from_utf8_lossy(f.iter().find(|(n, _)| *n == k.as_bytes()).map(|(_, v)| *v).unwrap_or(&[])).into_owned();
        Some(TaskInfo {
            tid: field(&f, "tid")? as u32,
            name: text("name"),
            state: field(&f, "state").unwrap_or(0) as i32,
            priority: field(&f, "prio").unwrap_or(0) as i32,
            core: field(&f, "core").unwrap_or(-1) as i32,
            run_ticks: field(&f, "ticks").unwrap_or(0) as u64,
            switches: field(&f, "switches").unwrap_or(0) as u64,
        })
    }
}

/// The load of one CPU core.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct CoreInfo {
    pub core: i32,
    pub running: i32,
    pub busy_ticks: u64,
    pub idle_ticks: u64,
    pub steals: u64,
    pub switches: u64,
}

impl CoreInfo {
    /// Parses the `core=.. running=.. ...` text of `core_info`.
    pub fn parse(line: &str) -> Option<CoreInfo> {
        let f = crate::process::fields(line.as_bytes());
        Some(CoreInfo {
            core: field(&f, "core")? as i32,
            running: field(&f, "running").unwrap_or(0) as i32,
            busy_ticks: field(&f, "busy").unwrap_or(0) as u64,
            idle_ticks: field(&f, "idle").unwrap_or(0) as u64,
            steals: field(&f, "steals").unwrap_or(0) as u64,
            switches: field(&f, "switches").unwrap_or(0) as u64,
        })
    }
}

pub fn tasks() -> Result<i64, i32> {
    get_int(scheduler_space()?, "tasks")
}

pub fn cores() -> Result<i64, i32> {
    get_int(scheduler_space()?, "cores")
}

pub fn ticks() -> Result<i64, i32> {
    get_int(scheduler_space()?, "ticks")
}

/// The raw `snapshot` text of the kernel (one line per task).
pub fn snapshot() -> Result<String, i32> {
    get_text(scheduler_space()?, "snapshot", &[])
}

/// Every scheduled task with its state, priority and CPU statistics.
pub fn snapshot_tasks() -> Result<Vec<TaskInfo>, i32> {
    Ok(snapshot()?.lines().filter_map(TaskInfo::parse).collect())
}

/// The raw `core_info` text of one CPU core.
pub fn core_info(core: i64) -> Result<String, i32> {
    get_text(scheduler_space()?, "core_info", &[Value::Int(core)])
}

/// The load of CPU core `core` (`ERR_INVAL` when there is no such core).
pub fn core_stats(core: i64) -> Result<CoreInfo, i32> {
    CoreInfo::parse(&core_info(core)?).ok_or(crate::ERR_PROTO)
}

/// Gives the CPU to the scheduler.
pub fn yield_now() -> Result<(), i32> {
    scheduler_space()?
        .call("yield", &[], &mut [Value::Nil; MAX_RET])
        .map(|_| ())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_task_line() {
        let t = TaskInfo::parse("tid=3 name=shell state=2 prio=5 core=1 ticks=120 switches=9\n").unwrap();
        assert_eq!(t.tid, 3);
        assert_eq!(t.name, "shell");
        assert_eq!((t.state, t.priority, t.core), (2, 5, 1));
        assert_eq!((t.run_ticks, t.switches), (120, 9));
        assert!(TaskInfo::parse("nothing").is_none());
    }

    #[test]
    fn parses_core_line() {
        let c = CoreInfo::parse("core=1 running=4 busy=10 idle=20 steals=2 switches=7").unwrap();
        assert_eq!(c.core, 1);
        assert_eq!(c.running, 4);
        assert_eq!((c.busy_ticks, c.idle_ticks, c.steals, c.switches), (10, 20, 2, 7));
    }
}
