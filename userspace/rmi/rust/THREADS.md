# Native RMI threads

LuOS native SDK threads share one address space; they are not Linux processes or emulated tasks.

Rust's `rmi::thread::spawn` uses the C SDK native thread implementation.
It accepts a `Send + 'static` closure and returns a unique join handle.
`join()` returns the closure result or a positive libc errno value. Dropping
the handle joins the worker. Panics abort the process. Use `rmi::sync::Mutex`
to protect data, `rmi::sync::Condvar` for predicate waits and notifications,
and `core::sync::atomic` for lock-free shared state.
`rmi::mem::RmiAlloc` serializes allocator metadata across threads.

The spawn API is explicitly unsafe because legacy Rust RMI service calls
reuse global response/argument scratch buffers and return borrowed values
with a static lifetime. No concurrent accesses to those buffers or references
derived from them may occur. The allocator and native thread/sync modules
do not use those buffers. The caller must also ensure any foreign APIs that
workers use are thread-safe. See the contract example for a worker using
independent Rust data, atomics and a mutex.

C++11 applications using the freestanding SDK can include
`<rmi/thread.hpp>`. The `rmi::thread` class offers native start/join,
unique ownership, move semantics and a destructor that joins.
`rmi::mutex` and `rmi::lock_guard` provide nonrecursive mutex and RAII
locking; `rmi::condition_variable` waits with a guard. The thread functions return positive errno values on failure;
guard construction/destruction aborts on synchronization failure.

Neither interface is a port of the corresponding full standard library.
A separate opt-in [GNU C++17 profile](../cxx/README.md) supports a
restricted selection of the actual GCC 14 `std::thread`, mutex,
condition variable, and unwind runtime in native RMI executables.
General C++ library support requires a target sysroot and rebuilt library.
Rust's `std` requires a target port of the standard library's platform
abstraction, not just an API wrapper.

## Guest regression tests

Build librmi.a and the independent C process contract, then:

    make -C userspace/rmi/examples cpp_thread_contract process_contract
    make -C userspace/rmi/rust/thread_contract

Run the resulting static executables inside LuOS, not the host. A
successful run prints `CPP THREAD CONTRACT PASS` or
`RUST THREAD CONTRACT PASS`. The Rust example also expects the C
`process_contract` executable at `/process_contract` and verifies argument,
environment and working-directory handling before printing
`RUST PROCESS CONTRACT PASS`.
