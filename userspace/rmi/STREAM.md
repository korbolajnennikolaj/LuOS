# Native RMI byte streams (C/C++)

Use a stream when **one producer must deliver ordered bytes to one consumer**. Keep RMI calls, variables and events for control. In particular, subscription queues in `rmi_event.c:ring_push` intentionally evict their oldest event under pressure; a stream never evicts accepted bytes to make room. A stream is not a broadcast, file, message queue, or crash-persistent log. Application messages need their own framing.

## Open, transfer, close

Include `<rmi/stream.h>` from `userspace/rmi/libc` and link `librmi.a`. The two sides execute in different RMI processes (or in the same process for loopback):

1. **Writer:** `id = rmi_stream_create(reader_pid)` offers a new stream to a live, successfully started RMI process. Save the positive ID. While the offer is pending writes return `RMI_ERR_AGAIN`.
2. **Reader:** `rmi_stream_accept(writer_pid, id)` returns that positive ID. If the ID isn't known, pass zero to accept the oldest pending offer from that writer. A missing offer returns `AGAIN`; bound retries or use an application deadline. Deliver specific IDs via an existing control call if multiplexing streams. Merely knowing an ID doesn't authorize I/O.
3. **Writer/reader:** call `rmi_stream_write/read(id, ptr, len)`, with a live buffer and **1..16384 bytes per call**. A positive result is the number of bytes accepted or read, possibly shorter than requested. Advance by **that** number. On `AGAIN` retain the entire untransferred suffix and retry later. On a negative read, ignore the destination contents. Use a single logical writer and reader, or serialize callers within each process if order between those callers matters.
4. **Clean finish:** `rmi_stream_finish(id)` closes the writer. Once all committed bytes have been read, the joined reader gets 0 (EOF) and calls `rmi_stream_release(id)`. Finishing before acceptance revokes the offer. If an empty stream needs to survive a late accept, coordinate acceptance using a control call first.
5. **Failure/cancellation:** `rmi_stream_abort(id)` or writer exit without finish lets a joined reader drain committed bytes, then returns `RMI_ERR_CLOSED`, not EOF. Reader release/exit cancels reception (discarding unread bytes); subsequent writes return `CLOSED` until the writer closes. Actor checks and process-exit cleanup apply before AND after acceptance. Releasing/finishing an endpoint while a transfer on that same endpoint is in flight returns `AGAIN` (retry). Repeated closes need not succeed.

All errors are returned directly, not through errno: `AGAIN` is temporary; `NOENT` means missing target/retired handle; `ACCESS` means not the authorized open endpoint; `NOSPACE` means stream limit reached (including eventual ID-space exhaustion); `INVAL` and `TOOBIG` reject invalid transfers. An old kernel returns `NOSYS`. No silent lossy fallback is provided. Successful write means **accepted by the FIFO**, not application-level acknowledgement.

## Bounds, lifetime and copy boundaries

The kernel reserves 16 fixed rings of 16 KiB (256 KiB payload BSS, plus metadata) even when idle. A process may hold at most 4 writer endpoints and 4 accepted reader endpoints. Pending invitations count against their writer. IDs increase monotonically; at signed-32-bit exhaustion new creates fail until reboot, rather than authorizing a stale ID. The initial peer lookup holds a process reference; subsequent checks compare the live object, not just its PID. Last-thread teardown clears its endpoints under the same metadata lock before the process is freed.

A short IRQ-safe lock reserves at most two contiguous spans in the ring. It is **not held over usercopy**. An in-flight operation pins its direction and slot. The writer copies user memory into free space, publishing only after all spans succeed. The reader copies committed bytes out and consumes only on success. A fault on the second span doesn't change stream cursors; only the caller's destination buffer may be partially overwritten. One read and one write may proceed concurrently; overlapping same-direction attempts return `AGAIN`.

This is **two payload copies per byte**, not zero-copy: producer → kernel ring → consumer. No per-chunk kernel heap allocation, RMI value encode/decode, arena duplication or message-node allocation on this path. Calling code (for example file I/O in `stream_wc`) may add its own copies. Polling retries cost syscalls and can increase latency; there is no blocking wait, scheduler notification, DMA contract, mmap, or cross-machine transport here.

## ABI

The opt-in operations append IDs 37–41 without changing `struct rmi_msg`, existing operation numbers or wire encoding. The descriptor is input-only; the syscall register contains the signed result (not `m.status`). Old operations are unchanged.

| Op | Inputs | Successful result |
|---|---|---|
| 37 CREATE | aux[0]=reader PID | new positive ID |
| 38 ACCEPT | aux[0]=writer PID, aux[1]=offer ID (zero=oldest) | accepted ID |
| 39 WRITE | aux[0]=ID, buf=source, buf_len=buf_cap=len | positive byte count |
| 40 READ | aux[0]=ID, buf=destination, buf_len=0, buf_cap=len | positive count or drained clean EOF (0) |
| 41 CLOSE | aux[0]=ID, aux[1]=READER/WRITER/ABORT_WRITER | 0 |

## Build and verification

From the repository root:

```sh
userspace/rmi/tests/stream/run.sh
TEST_CFLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" userspace/rmi/tests/stream/run.sh
make -C userspace/rmi/libc
make -C userspace/rmi/examples stream_wc stream_bench
make -j2 build/src/components/RMI/rmi_stream.o build/src/components/RMI/rmi_doorbell.o \
  build/src/components/RMI/rmi_servant.o build/src/components/RMI/rmi_wire.o build/src/kernel/proc/process.o
```

The host suite compiles the **actual handler and public C binding**, substitutes pthread locks/process identity/usercopy/trap, tests capacity and quotas, wraparound, failed second-span copy, in-flight close, abnormal teardown, delayed peers, stale IDs and a 1 MiB + 123-byte threaded transfer. It also runs the real `stream_wc` example entry point with host file/child adapters on empty and binary files. It does not exercise privileged instructions, the LuOS page-fault path, interrupt handling, real processes or the scheduler.

For a **guest integration check**, build the patched kernel in the normal LuOS build environment. Put the example ELF and an input file on a mounted LuOS disk. Run `rmi exec /stream_wc /input` in the guest shell; compare its bytes and newline counts against `wc -c -l input` on the original. The producer uses the existing fs read API and feeds one child using the raw FIFO. Run on a disposable VM first; no kernel boot is required by the host tests.

For a reproducible **guest A/B**, run `rmi exec /stream_bench`. The benchmark validates every received chunk for both paths, warms both paths, then alternates order across four paired runs. Each run transfers 1024 × 4096 bytes through either publish/poll (one subscriber, no backlog) or stream write/read (one self-connected FIFO). Report median elapsed times along with VM, CPU, build and chunk size; these are loopback transport costs, not cross-core or disk throughput. No guest performance or speedup is asserted without those timings.

## In-place option: one shared slot with a control FIFO in each direction

`shared_stream.c` brings the two transports together. The producer owns one
16 KiB fixed-size mapped slot; the consumer maps the same backing read-only.
The producer **generates bytes directly into the slot**, stores the sequence
number with release ordering, and sends an 8-byte {sequence,length} descriptor.
The consumer checks the sequence with acquire ordering and reads the mapped
bytes directly. Only after consumption does it acknowledge the sequence on
the reverse FIFO. A missing/invalid ACK times out or aborts the transfer:
the producer does not recycle the slot. There is only one outstanding block.
This is cooperative ownership, not kernel-enforced freezing of the writer.

Only control records traverse the raw FIFO. In the 64-block regression the
consumer checks 1,032,013 generated payload bytes, while FIFO enqueue counts
772 control bytes (64 × (8+4) + a 4-byte initial map acknowledgement).
These numbers exclude syscall descriptors, bookkeeping and page faults;
they are not throughput measurements. Creation zeros pages, mapping has
setup cost, and a caller starting with bytes in some other memory must
still copy them into the slot. No device/DMA path is claimed.

**Audience matters:** the example deliberately uses non-sensitive synthetic
data and a PUBLIC_READ symbol. Stream control is PID-checked; the shared
payload is **not** confidential to the two endpoints. Existing map grants
survive ACL tightening and symbol removal until the holder unmaps/exits.
Use the copied FIFO instead where process-private delivery is required.
Software write checks for RO views add a per-mm gate to RMI copyout and
clear; throughput and contention on real LuOS have not been measured.

Build `make -C userspace/rmi/examples shared_stream` after rebuilding the
library; install the static ELF in the same patched guest and run
`rmi exec /shared_stream`. The unprivileged host entry-point test uses
two separate RO/RW mappings of one host tempfile, process adapters, and the
real FIFO. Separately, `sh tests/shared/run.sh` exercises the **actual**
LuOS mapping/permission/backing code with emulated CPU page tables and
host allocation. Neither is a guest boot or real TLB/SMP timing test.
See also the [direct-view verification notes](../../tests/shared/README.md).
