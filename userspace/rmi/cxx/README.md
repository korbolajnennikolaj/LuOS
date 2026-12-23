# GNU C++17 native threading profile

With GCC 14 and matching x86-64 glibc development headers and static GNU
C++ archives, the native SDK can link a restricted selection of the actual
GNU C++ standard library without linking glibc or calling Linux syscalls:

    make -C userspace/rmi/libc
    make -C userspace/rmi/cxx

Run `std_thread_contract` within LuOS. It uses the toolchain's unmodified
`<thread>`, `<mutex>`, `<condition_variable>`, and real
`libstdc++.a` / `libgcc_eh.a`, not replacement classes in namespace
`std`. The Makefile rejects executables that contain an ELF interpreter or
dynamic segment. The profile uses a fixed-address static ELF and GNU
section garbage collection, the native pthread backend, a standalone
startup path running C++ global initializers and destructors, native
per-thread C++ exception state, and a static ELF unwind table lookup.

Static local-exec ELF TLS is supported for a fixed-address ET_EXEC: the
loader validates the PT_TLS initializer is within a readable PT_LOAD; the
SDK copies .tdata and clears .tbss for main and each RMI pthread before
running application code, and invokes registered thread-local destructors
before releasing the thread block. The template is limited to 64 MiB with
power-of-two alignment at most 4096. x86-64 FS:0 points to the current
native thread block, not a Linux/glibc thread descriptor.

The tested surface is creation and joining of native `std::thread`,
`std::mutex` and lock guards, untimed condition variable waiting and
notification, `std::thread::hardware_concurrency`, short
`std::this_thread::sleep_for` / `yield`, and integer exceptions caught in
workers with RAII lock cleanup. Use matching host headers when compiling
C++ sources, not the native compact pthread struct declarations. The GNU
x86-64 layout is checked for the mutex lock word and condition sequence
field; the rest of the glibc pthread data layout is not implemented.

This profile is not a general GNU/Linux ABI translation layer or a full
C++ sysroot. Dynamic TLS models, dynamic libraries, detached
std::threads, timed condition waits, host-specific atomics that invoke
Linux syscalls, non-C locales, and general libc/iostream/filesystem
facilities are not supported by this profile. Programs must join workers
and return from main to execute C++ static destructors. Code requiring
unsupported APIs may not link. More extensive compatibility requires a
target-built standard library and libc.
