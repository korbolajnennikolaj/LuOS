# Process API

Native RMI processes use the existing private doorbell and process space.
`spawn_options(path, args, env, cwd)` accepts packed NUL-terminated argument
and environment strings, including empty arguments, with 62 argument and 64
environment entries (16 KiB per blob). The child's argv[0] is path. An empty
cwd inherits the calling process's current working directory. Relative cwd is
resolved against the caller's directory; relative executable paths are
resolved against the child's directory. The caller's cwd is unchanged.
Environment is explicit, not inherited. Existing spawn/spawn_env symbols
retain their original wire formats.

A process spawned by the process space must be reaped by its parent through
wait or wait_try; concurrent waits can succeed only once, and the child
remains in the process table until reaped. Process termination by kill reports
the RMI signal encoding (0x10000 | 9). Parent termination releases ownership
of its child records; it does not implicitly terminate the children.
Resource exhaustion returns an error rather than silently dropping a record.
IPC remains available through the RMI stream and shared view APIs, not implicit
stdin/stdout pipes.

## C

```c
char *args[] = {"first", "", "third", NULL};
char *env[] = {"MODE=test", NULL};
int pid = rmi_process_spawn_options("/bin/tool", args, env, "/work");
int status;
if (pid > 0 && rmi_process_wait(pid, &status) == pid) { /* inspect status */ }
```

See `rmi/process.h` for raw statuses and WNOHANG.

The POSIX subset uses `<spawn.h>` (`posix_spawn` with NULL attributes and
file actions, arbitrary argv[0], explicit envp), `<sys/wait.h>` (positive-pid
`waitpid`, WNOHANG, conventional WIFEXITED/WEXITSTATUS/WIFSIGNALED/WTERMSIG),
and `<signal.h>` (positive-pid SIGKILL). Non-child waitpid reports ECHILD.
No PATH search, group selection, job control, other signals, or spawn file
actions are implemented; unsupported operations return EOPNOTSUPP.
The kernel `spawn_argv` symbol adds a fifth argv0 string to spawn_options.

## Rust

```rust
use rmi::process::Command;
let status = Command::new("/bin/tool")
    .args(["first", "", "third"])
    .env("MODE", "test")
    .current_dir("/work")
    .status()?;
```

## MicroPython

```python
import subprocess
result = subprocess.run(["/bin/tool", "first", "", "third"],
                        cwd="/work", env={"MODE": "test"})
print(result.returncode)

p = subprocess.Popen(["/bin/tool"])
print(p.pid, p.poll())
p.kill()
print(p.wait())
```

The supported subset starts ELF files directly, takes an argv list/tuple and
optional cwd/env, and supports Popen.pid/args/returncode, wait(), poll(), kill(),
run() with a CompletedProcess result, and call() returning a code. Normal
return codes are nonnegative; signal termination becomes a negative signal in
these standard-style wrappers. Lower-level spawn/wait/poll/kill functions use
native RMI statuses; low-level polling consumes completed statuses.

There is no shell interpretation, PIPE, output capture, timeout, check=True,
or implicit environment inheritance. `rmi.process.spawn(path,args,env,cwd)`
has the raw pid-based interface.

## Lua

```lua
local rmi = require("rmi")
local pid = assert(rmi.process.spawn("/bin/tool", {"first", "", "third"},
                                     {"MODE=test"}, "/work"))
local status = assert(rmi.process.wait(pid))
```

Arguments to Lua spawn may use tables; environment entries use KEY=VALUE
strings. The wait_try operation returns -1 while running or -2 for an
unknown/reaped child. Coroutine scheduling remains within one Lua VM. Lua's standard `require`
loads text modules from `package.path` (default `./?.lua;./?/init.lua`),
honors the searchers table and caches modules in `package.loaded`. Preload
modules and `package.searchpath` are supported; native shared libraries are
not. Standard `os.getenv` reads the process environment. `io.lines` retains
its file until the iterator is finished and closes iterator-owned files at
EOF or on early exit from a generic for loop. No shell is installed by this
port: `os.execute` and `io.popen` do not interpret shell commands.

## Guest regression

Run `userspace/rmi/examples/process_contract.sh` to build the static ring-3
ELF. Copy it into the guest at `/process_contract` and launch it by that
absolute path. Copy the accompanying Python and Lua contract scripts to the
guest and run them using LuOS' MicroPython and Lua interpreters.
