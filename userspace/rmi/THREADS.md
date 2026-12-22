# Native RMI threads and synchronization

Static x86-64 programs can run multiple scheduled ring-3 threads inside one RMI
process. They share the original page table, file descriptors, cwd and RMI
principal. Each has a separate user and kernel stack, register/FPU context and
FS base. Creating a thread grants no new access to another process. A process
remains the isolation boundary: untrusted code belongs in a separate process.

## C interface

Include `<pthread.h>` from the RMI SDK and link `librmi.a`. The subset includes
default joinable threads, self/equal/exit, normal process-private mutexes,
condition variables, pthread_once and thread-specific keys. A worker returns a pointer or
calls `pthread_exit(result)`. Its result must not point into its own stack or
TLS. Exactly one successful join synchronizes with completion and reclaims the
mapping. A simultaneous competing join fails, and a consumed handle cannot be
joined again. A worker cannot join itself. Joining the initial thread is not
supported. Returning from `main` exits the whole process; `pthread_exit` from
the initial thread lets workers continue.

    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static int total;
    static void *increment(void *unused) {
        (void)unused;
        pthread_mutex_lock(&lock);
        ++total;
        pthread_mutex_unlock(&lock);
        return NULL;
    }

    /* In main: check each error number (returned directly, not via errno). */
    pthread_t worker;
    int err = pthread_create(&worker, NULL, increment, NULL);
    if (!err) err = pthread_join(worker, NULL);

Always wait on condition variables in a predicate loop with the same mutex.
`pthread_key_create` supports per-thread values and optional destructors, run
up to `PTHREAD_DESTRUCTOR_ITERATIONS` times on normal thread exit. Deleting a
key does not invoke its destructor. C's RMI reply buffers, temporary value
arena and errno are per thread. Keep an arena-owned result on its originating
thread or copy it before the arena is reset. Serialize access to shared FILE
objects and application buffers. Do not mix concurrently modified environment
arrays with reads.

`<rmi/thread.h>` also exposes aligned 32-bit process-private futex wait/wake
and explicitly *cooperative* cancellation. `rmi_thread_cancel(t)` records a
request; the worker exits at `rmi_thread_testcancel()`. It does not interrupt
a blocking I/O call. Do not call testcancel while the worker holds application
locks. Process termination stops all threads without executing application
destructors. There is no asynchronous pthread cancellation, detach, robust or
recursive mutex, process-shared futex, arbitrary attributes or dynamic ELF
TLS. The native C FS layout is not a Linux/glibc thread control block.

## Wire ABI

The new doorbells take a read-only v1 `rmi_msg`. The syscall register carries
the signed full-width result; negative values are existing RMI errors. They
operate on the *current* process, not on caller-supplied process IDs.

| Operation | Input | Result |
|---|---|---|
| 50 CREATE | aux: entry PC, initial RSP, argument, FS base | positive TID |
| 51 EXIT | none | never returns |
| 52 JOIN | target TID | original creation argument (consumes completion) |
| 53 FUTEX_WAIT | aligned user address, expected u32, timeout_ms (0: indefinite) | 0 or AGAIN/TIMEOUT/INTR/error |
| 54 FUTEX_WAKE | address, max count | number woken |
| 55 TLS | none | current FS base |
| 56 SELF | none | current TID |
| 57 CANCEL | target TID | recorded |
| 58 CANCELLED | none | 0 or 1 |

A raw CREATE starts the supplied user entry with its argument in RDI and
RSP congruent to 8 mod 16. The caller must provide valid mappings for the
entry, stack and any TLS, end its entry through EXIT rather than returning,
and keep mappings live until join. Addresses must be in the user half; an
unmapped entry or exhausted stack faults the owning process. The C wrapper
allocates 1 MiB for the stack plus per-thread storage; no dedicated guard
page is provided. A process can hold 64 active or completed-but-unjoined
worker records, subject to global task/memory limits. Process exit reclaims
all remaining mappings and records. Copied executables using the older
operations retain their ABI; new code requires a kernel providing ops 50–58.

## Checks

Build with `make -C userspace/rmi/libc` and
`make -C userspace/rmi/examples thread_contract cpp_thread_contract`.
Run the native binaries with `rmi exec` inside LuOS. The C contract exercises
mutex/condvar contention, join consumption, cooperative cancellation, private
TLS and heap state, plus competing joiners. It prints each worker's sampled
APIC ID; distinct IDs show execution on different virtual CPUs, not a measured
speedup. Host TLS/allocator coverage: `userspace/rmi/tests/thread_runtime/run.sh`.
See [Rust thread support](rust/THREADS.md) and [process support](PROCESS.md).

To build and boot the cross-language suite, run
`python3 scripts/test_rmi_runtime.py --help` and configure the Limine path.
The harness needs x86-64 GCC/G++ 14, the matching GNU C++ static archives,
Rust, NASM, Python 3, xorriso, a Limine BIOS distribution and QEMU x86-64.
It does not require hardware virtualization. See the [GNU C++ profile](cxx/README.md)
and [MicroPython process and I/O contract](../script/tests/MICROPYTHON.md).
