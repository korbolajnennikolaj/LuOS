# MicroPython runtime

Source modules and packages are imported from the mounted filesystem via
`sys.path` (initially the process working directory). Source modules are limited
to 1 MiB. The usual imports and module namespaces are available, without executing
arbitrary text synthesized from worker arguments.

`multiprocessing.Process(target=worker.func, args=(...))` starts a fresh process
with a fresh MicroPython interpreter. Place `worker.py` in the inherited
working directory (or an importable package there). `target` must be a named,
top-level function of that imported module, not a local function, lambda or
function of `__main__`. Arguments can be native signed integers, strings
(without NUL), booleans and `None`. The normal RMI spawn limits also apply.
`start()`, `join([timeout])`, `is_alive()`, `pid`, `exitcode`, `kill()` and
`terminate()` are supported. Termination uses SIGKILL; no signal handlers run.
A worker exception produces exit code 1. Join started processes to release their
child records. `Pipe(duplex=False)` supports passing one fresh writing endpoint to a child
in its `args`. The parent keeps the receiving endpoint; the child uses
`send_bytes(data)`, the parent uses `recv_bytes([maxlength])`. Messages are
length-framed across the native RMI stream and limited to 1 MiB. Close both
endpoints; drain the pipe before joining. The start handshake is bounded to
five seconds, and a failed handshake kills/reaps the new child. Duplex pipes,
multiple pipes per child, sending the read endpoint to the child, arbitrary
object serialization and Connection.poll are not provided. Once connected,
read and write block like ordinary pipes until data, space or peer closure.
Global Python objects are not shared. This is a spawn-only
subset; `_thread`, `threading`, shared-object `Queue`, `Pool`, `Manager`,
`fork` and pickling arbitrary objects are not provided.

The `time` module exposes the kernel's wall clock in Unix seconds and nanoseconds
(`time`, `time_ns`), its monotonic clock (`monotonic`, `monotonic_ns`) and the
standard modular ticks operations. Calendar conversion uses UTC.
`time.time()` is wall-clock time, not uptime: use `time.monotonic()` for elapsed
time, and the ticks functions for MicroPython deadlines. `collections.deque`
uses the upstream MicroPython implementation.

Run `multiprocessing_contract.py` from the directory containing `mp_worker.py`
on the guest (`python-file multiprocessing_contract.py`). This tests two
independent VMs, argument transport, join, and failure status; the timing output
is diagnostic and not by itself proof of parallel execution.

`run_host_micropython.sh` links the same compiled interpreter with a minimal hosted
process/filesystem transport. It tests interpreter behavior and OS-process
isolation under Linux, not the LuOS doorbell or kernel scheduling.

`stdlib_contract.py` covers text/binary file modes, exclusive creation, invalid
mode rejection, garbage-collecting file objects, BytesIO, and deque. It requires
a writable filesystem.
