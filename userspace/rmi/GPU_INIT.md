# Initializing the graphics driver stack via RMI

The `gpu` named space exposes two administrative functions:

- `init(path:str) -> (newly_bound:int, started:int)`: select an absolute path
  to a firmware directory or readable ZIP archive, probe unbound GPU
  controllers, refresh the GPU registry and refresh Mesa PRIME selection
  if the stack started. `started` is 0 or 1. A successful count of zero may
  mean hardware was already initialized, or no new driver bound.
- `start_stack() -> int`: preserve the selected firmware source and perform
  the same operation, returning the number of new driver bindings. Positive
  return values are no longer treated as RMI I/O errors.

Example from the trusted kernel shell:

    rmi call gpu init /firmware.zip
    rmi call gpu stack_status

`gpu-init /firmware.zip` and `gpu-init /firmware` in the same shell use the
same implementation. `gpu-reinit PATH` remains a separate explicit,
potentially disruptive operation that unbinds and probes GPU controllers.
Initialization does not automatically invoke `gpu-reinit`.

Both administrative RMI functions are private to the kernel principal. This
LuOS revision has no per-process administrator/capability identity; arbitrary
ring-3 applications must not be allowed to select a global firmware source or
reprobe devices. `gpu.stack_status()` and `gpu.stack_started` remain public
read-only. A future privilege/capability system can deliberately grant these
administrative operations. Existing application scripts that relied on public
`start_stack()` must move that setup into the trusted shell.

The call reports `INVAL` for malformed path or non-ZIP file, `NOENT` for
missing source, `NOMEM` for allocation failure, `BUSY` for concurrent probe
or an existing render client, `TIMEOUT` if the driver does not return within
20 seconds of probe launch, and `IO` for other failures. A failed source
selection leaves the old source intact. A successful source selection is not
rolled back merely because no driver binds. A timed-out driver remains busy
until its outstanding probe worker returns; another probe is not forced into
an unknown driver state. This is not a GPU execution/surface capability check;
inspect the actual renderer and available modes before launching a game.

Host regressions: `sh tests/host/gpu_init.sh` exercises the RMI adapters and
probe state/ordering with fake LKPI/firmware and a host-safe lock shim; the
registration checks ensure the two administrative methods are private. It
does not execute GPU drivers or require a monitor.
