// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

//! mp_demo - processes and scheduler through the `rmi` crate.
//!
//! Started without arguments the program is the parent: it spawns three
//! copies of its own executable (the child mode below), polls one of
//! them with `try_wait`, kills another one and reaps it with `wait`,
//! waits for the last one, lists the process table and prints a
//! scheduler snapshot.
//!
//! `mp_demo child <name> <exit-code> <sleep-ms>` is the child mode: it
//! prints its arguments and environment, sleeps and exits with the code.

#![no_std]
#![no_main]

extern crate alloc;
extern crate rmi;

use alloc::string::{String, ToString};
use alloc::vec::Vec;
use core::ffi::CStr;
use core::panic::PanicInfo;
use rmi::process::Command;
use rmi::scheduler;

#[global_allocator]
static ALLOC: rmi::mem::RmiAlloc = rmi::mem::RmiAlloc;

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    rmi::exit(101)
}

#[no_mangle]
pub extern "C" fn rust_eh_personality() -> i32 {
    0
}

/// The prebuilt `alloc` library of the toolchain keeps cleanup code
/// that calls `_Unwind_Resume` (for example in `format!`). Nothing can
/// unwind here (panic = "abort"), but the program is linked with
/// `-nostdlib`, so the symbol has to be supplied.
#[no_mangle]
extern "C" fn _Unwind_Resume(_exception: *mut core::ffi::c_void) -> ! {
    rmi::exit(102)
}

/// The C string at `p` ("" for a NULL pointer).
///
/// # Safety
/// `p` must be NULL or point to a NUL-terminated string that lives as
/// long as the program.
unsafe fn cstr(p: *const u8) -> &'static str {
    if p.is_null() {
        return "";
    }
    CStr::from_ptr(p as *const core::ffi::c_char).to_str().unwrap_or("")
}

/// Reads up to `max` strings from a NULL-terminated array of C strings.
///
/// # Safety
/// `ptr` must be NULL or point to an array that ends with a NULL entry
/// after at most `max` strings.
unsafe fn strings(ptr: *const *const u8, max: usize) -> Vec<String> {
    let mut out = Vec::new();
    if ptr.is_null() {
        return out;
    }
    for i in 0..max {
        let p = *ptr.add(i);
        if p.is_null() {
            break;
        }
        out.push(cstr(p).to_string());
    }
    out
}

#[no_mangle]
pub extern "C" fn main(argc: i32, argv: *const *const u8) -> i32 {
    if argc < 0 || argv.is_null() {
        return 2;
    }
    let args = unsafe { strings(argv, argc as usize) };
    /* The environment follows the NULL terminator of argv (System V ABI);
     * rmi_start.c hands only argc and argv to main(). */
    let env = unsafe { strings(argv.add(argc as usize + 1), 256) };
    if args.get(1).map(String::as_str) == Some("child") {
        child(&args, &env)
    } else {
        parent(&args)
    }
}

/// Child mode: `mp_demo child <name> <exit-code> <sleep-ms>`.
fn child(args: &[String], env: &[String]) -> i32 {
    let name = args.get(2).map(String::as_str).unwrap_or("?");
    let code = args.get(3).and_then(|s| s.parse::<i32>().ok()).unwrap_or(0);
    let sleep_ms = args.get(4).and_then(|s| s.parse::<u64>().ok()).unwrap_or(0);
    match rmi::process::id() {
        Ok(pid) => rmi::print!("child {name}: pid {pid}, argv = ["),
        Err(e) => rmi::print!("child {name}: pid unknown (error {e}), argv = ["),
    }
    for (i, a) in args.iter().enumerate() {
        if i > 0 {
            rmi::print!(" ");
        }
        rmi::print!("\"{a}\"");
    }
    rmi::println!("]");
    if env.is_empty() {
        rmi::println!("child {name}: environment = []");
    } else {
        rmi::print!("child {name}: environment = [");
        for (i, v) in env.iter().enumerate() {
            if i > 0 {
                rmi::print!(", ");
            }
            rmi::print!("{v}");
        }
        rmi::println!("]");
    }
    if sleep_ms > 0 {
        let _ = rmi::time::sleep_ms(sleep_ms);
    }
    rmi::println!("child {name}: exiting with code {code}");
    code
}

/// Parent mode: spawn, try_wait, kill, wait, list, scheduler.
fn parent(args: &[String]) -> i32 {
    let me = args.first().map(String::as_str).unwrap_or("/mp_demo");

    rmi::print!("== mp_demo parent: ");
    match rmi::process::current() {
        Ok(p) => rmi::print!("pid {}, exe {}, ", p.pid, p.exe),
        Err(e) => rmi::print!("pid {} (no record, error {e}), ", rmi::process::id().unwrap_or(-1)),
    }
    match rmi::process::count() {
        Ok(n) => rmi::println!("{n} processes in the table"),
        Err(e) => rmi::println!("process count unknown (error {e})"),
    }

    // 1. spawn_env: alice gets arguments and an environment.
    let mut alice = Command::new(me)
        .arg("child")
        .args(["alice", "7", "400"])
        .env("DEMO", "spawn_env")
        .env("LANG", "rmi")
        .spawn();
    // 2. spawn: bob sleeps for a long time and gets killed.
    let mut bob = Command::new(me).arg("child").args(["bob", "3", "60000"]).spawn();
    // 3. spawn: carol exits quickly; wait() blocks for her.
    let mut carol = Command::new(me).arg("child").args(["carol", "0", "150"]).spawn();
    for (what, child) in [("alice, args + env", &mut alice), ("bob, args", &mut bob), ("carol, args", &mut carol)] {
        match child {
            Ok(c) => rmi::println!("[spawn]    {what}: pid {}", c.id()),
            Err(e) => rmi::println!("[spawn]    {what}: error {e}"),
        }
    }

    // The full record of a child is readable by its parent.
    if let Ok(c) = &alice {
        match rmi::process::info(c.id()) {
            Ok(i) => rmi::println!(
                "[info]     pid {}: name={} exe={} cwd={} threads={} done={}",
                i.pid,
                i.name,
                i.exe,
                i.cwd,
                i.threads,
                i.done
            ),
            Err(e) => rmi::println!("[info]     pid {}: error {e}", c.id()),
        }
    }

    // try_wait does not block: poll until alice exited.
    if let Ok(child) = alice.as_mut() {
        let pid = child.id();
        let mut polls = 0u32;
        loop {
            polls += 1;
            match child.try_wait() {
                Ok(Some(status)) => {
                    rmi::println!("[try_wait] pid {pid} exited with {status} after {polls} polls");
                    break;
                }
                Ok(None) => {
                    if polls == 1 {
                        rmi::println!("[try_wait] pid {pid} is still running");
                    }
                    if polls >= 200 {
                        rmi::println!("[try_wait] pid {pid} still running after {polls} polls, giving up");
                        break;
                    }
                    let _ = rmi::time::sleep_ms(10);
                }
                Err(e) => {
                    rmi::println!("[try_wait] pid {pid}: error {e}");
                    break;
                }
            }
        }
        // The pid is reaped now: asking again is an error.
        match rmi::process::try_wait(pid) {
            Ok(answer) => rmi::println!("[try_wait] pid {pid} again: {answer:?}"),
            Err(e) => rmi::println!("[try_wait] pid {pid} again: error {e} (unknown or already reaped)"),
        }
    }

    // kill stops bob; wait() reaps him.
    if let Ok(child) = bob.as_mut() {
        let pid = child.id();
        match child.kill() {
            Ok(()) => rmi::println!("[kill]     pid {pid} killed"),
            Err(e) => rmi::println!("[kill]     pid {pid}: error {e}"),
        }
        match child.wait() {
            Ok(status) => rmi::println!("[wait]     pid {pid} reaped: {status}"),
            Err(e) => rmi::println!("[wait]     pid {pid}: error {e}"),
        }
    }

    // wait() blocks until carol exited.
    if let Ok(child) = carol.as_mut() {
        let pid = child.id();
        match child.wait() {
            Ok(status) => rmi::println!("[wait]     pid {pid} exited with {status}"),
            Err(e) => rmi::println!("[wait]     pid {pid}: error {e}"),
        }
    }

    // Command::status() and Command::output() run a program to the end.
    match Command::new(me).arg("child").args(["dave", "5", "0"]).status() {
        Ok(status) => rmi::println!("[status]   dave exited with {status}"),
        Err(e) => rmi::println!("[status]   dave: error {e}"),
    }
    match Command::new(me).arg("child").args(["erin", "1", "0"]).output() {
        Ok(out) => rmi::println!("[output]   erin exited with {}, {} bytes of stdout", out.status, out.stdout.len()),
        Err(e) => rmi::println!("[output]   erin: error {e}"),
    }

    // The whole process table.
    match rmi::process::list() {
        Ok(list) => {
            rmi::println!("[list]     {} processes:", list.len());
            for p in &list {
                rmi::println!("  pid={} ppid={} threads={} abi={} exe={}", p.pid, p.parent, p.threads, p.abi, p.exe);
            }
        }
        Err(e) => rmi::println!("[list]     error {e}"),
    }

    // The scheduler.
    let cores = scheduler::cores().unwrap_or(0);
    match (scheduler::tasks(), scheduler::ticks()) {
        (Ok(tasks), Ok(ticks)) => rmi::println!("[scheduler] {tasks} tasks on {cores} cores, {ticks} ticks"),
        (Err(e), _) | (_, Err(e)) => rmi::println!("[scheduler] error {e}"),
    }
    for core in 0..cores {
        match scheduler::core_stats(core) {
            Ok(c) => rmi::println!(
                "[core {}]   running={} busy={} idle={} steals={} switches={}",
                c.core,
                c.running,
                c.busy_ticks,
                c.idle_ticks,
                c.steals,
                c.switches
            ),
            Err(e) => rmi::println!("[core {core}]   error {e}"),
        }
    }
    match scheduler::snapshot_tasks() {
        Ok(tasks) => {
            rmi::println!("[snapshot] {} tasks:", tasks.len());
            for t in &tasks {
                rmi::println!(
                    "  tid={} name={} state={} prio={} core={} ticks={} switches={}",
                    t.tid,
                    t.name,
                    t.state,
                    t.priority,
                    t.core,
                    t.run_ticks,
                    t.switches
                );
            }
        }
        Err(e) => rmi::println!("[snapshot] error {e}"),
    }
    let _ = scheduler::yield_now();
    0
}
