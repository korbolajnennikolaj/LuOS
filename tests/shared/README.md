# Native RMI direct shared views

Named, opt-in shared memory, not a new wire value. The existing `rmi_buffer`
creates memfd-backed storage; `rmi_map` returns an fd, not a virtual address.
Ordinary strings, bytes, calls and event payloads still marshal by value.

Only the owner of an `RMI_GLOBAL` space can create a **new** direct-view
buffer. It starts private even when the space is public. It consists of
zeroed, dedicated 4096-byte pages; use a page-multiple byte length from
4096 to 1 MiB. No mapping exposes a partial backing page. Physical memory is
charged once until the last symbol/view reference, up to 64 MiB total.
A process can hold up to 64 views or 16 MiB of mapped extent, whichever
limit comes first. Multiple views into the same backing count separately.
No raw foreign address, generic file descriptor, executable mapping, size
change, partial unmap, or private-to-public implicit conversion is supported.
Existing RMI and Linux memfds remain separate.

```c
#include <rmi/shared.h>
/* Producer: check errors on every step. PUBLIC_READ means *all* readers. */
int make_sample(rmi_space_t sp) {
    void *base;
    int r = rmi_shared_create(sp, "sample", RMI_SHARED_PAGE);
    if (r) return r;
    r = rmi_shared_map(sp, "sample", RMI_SHARED_PAGE, RMI_SHARED_RW, &base);
    if (r) return r;
    ((unsigned char *)base)[0] = 42; /* write in place before publishing */
    r = rmi_access_set(sp, "sample", RMI_ACCESS_PUBLIC_READ);
    int unmap = rmi_shared_unmap(base, RMI_SHARED_PAGE);
    return r ? r : unmap;
}
```

A reader imports the same global space and calls `rmi_shared_map` with
`RMI_SHARED_RO` and the **exact agreed length**. The kernel picks a VA in
that reader's address space and maps the same physical pages on fault.
To map RW the caller needs **both** read and write permission. The creator
holds the name until space unload or process exit. Tightening access prevents
new grants; **it does not recall an issued view**. An existing view survives
unlink or owner exit until the reader unmaps it or exits. Recreating the
same name creates unrelated zeroed pages. Do not publish confidential data
with a public ACL; these public ACLs are not per-peer capabilities.

Synchronize concurrent users yourself (for example release/acquire sequence
numbers and a ready/ack protocol). Do not mutate a slot until every intended
reader has finished. Transfer offsets and lengths within the agreed object,
never virtual addresses. This API removes the payload copy once you produce
and consume those pages in place. It does not imply zero-copy filesystem,
device, networking, scripting, ordinary stream, or event transport.

The kernel serializes each RMI copy-to-userspace/clear with admission of new
read-only views, checking overlaps only if that process has RO views. This
protects those pages even for supervisor writes without changing CPU boot
flags. The synchronization gate is distinct from the VM lock so faults
during the normal copy can still take the VM lock. Ordinary ABI/Linux
usercopy is unchanged.

## Verification

From the repository root:

```sh
sh tests/shared/run.sh
make -C userspace/rmi/libc
make -C userspace/rmi/examples shared_contract
```

The host suite uses real RMI admission/ACLs, VFS backing and VM faults,
but simulates CPU page tables and page allocation. For a real guest test,
install `userspace/rmi/examples/shared_contract` as `/shared_contract` in
the guest and run `rmi exec /shared_contract` on the updated LuOS kernel.
It spawns a separate reader, checks private/public-read admission, shares
two-page synthetic data, and exercises holder exit, unload and unmap.
A successful run reports `RMI shared-view contract: 0`.
