# LuOS

A hobby x86-64 kernel built from scratch, booted via [Limine](https://limine-bootloader.org), with BIOS and UEFI support. It includes its own drivers, filesystems, and Lua and MicroPython interpreters running in ring 3 (outside the kernel), capable of running scripts directly from attached disks and USB drives.

## Kernel Features

| Subsystem | What's implemented |
|---|---|
| Boot | Limine, BIOS and UEFI |
| Memory | Heap allocator based on a red-black tree (fast block lookup/insert/delete) that grows on demand; PAT with WB/WT/UC-/UC/WP/WC page types; ioremap/vmap windows with 2 MiB pages; physically contiguous DMA buffers; cross-CPU TLB shootdown |
| PCI | PCIe ECAM (MCFG) with 4 KiB config space, BAR sizing, capability and extended-capability walks, bridge topology, MSI and MSI-X with any vector on any CPU, dynamic interrupt vectors |
| Storage | AHCI, ATA/IDE, NVMe, RAM disk (Limine modules / initrd), MBR and GPT partitions |
| USB | xHCI (USB 3.0), EHCI (USB 2.0), OHCI/UHCI (USB 1.1), external hubs (incl. USB 3.0 and Transaction Translators), USB Mass Storage, USB hotplug, composite devices split into functions (IAD, UAC collections, CDC unions — e.g. a webcam is *Video* + *Audio*), isochronous transfers on all four controllers (EHCI iTD/siTD) |
| Audio | Intel HD Audio (codec graph parsing, automatic output/input paths, jack-sense automute), AC'97 (ICH and compatibles, variable rate), USB Audio Class 1 and 2 playback and capture (webcam/headset microphones, asynchronous feedback, full and high speed) with hotplug; any PCM format/rate/channel count is converted on the fly; FreeBSD-compatible quirk tables; simultaneous output to several devices at once (multi-output routing: jack + speakers + a second controller) |
| GPU | GPU stack on the linuxkpi subsystem, which runs GPU drivers through Mesa and the Linux DRM code; kernel-space GL/Vulkan batches, KMS multi-monitor management with resolution / refresh-rate / brightness controls and built-in kernel-space cube demos. External cards are not initialized by default — `gpu-init PATH` starts them |
| Filesystems | FAT12/16/32 and exFAT (read/write, `mkfs`), ramfs, ext2/ext3 (read/write, `mkfs`), ext4, NTFS, ISO9660 with Rock Ridge and Joliet, tar/cpio initrd (read-only), per-volume locking for parallel I/O and a shared sector cache — see [Filesystems](#filesystems) |
| Userspace | RMI servants in ring 3: static ELF images with the RMI ABI, processes and threads, demand-paged and shared mmap, memfd, futex, TLS, AVX state, pipes, files on every mounted volume and in the built-in filesystem. Arbitrary Linux programs are **not** executed: the Linux system call ABI is reserved for the Mesa host and the GPU stack — see [userspace/tests](userspace/tests) |
| Scripting | Lua and MicroPython in ring 3 — both interpreters are linked into the kernel image as the `/rmi-script-servant` ELF and started from memory, so they work with or without a mounted filesystem; `.lua` and `.py` scripts can be run directly from disk or a USB drive; the kernel Mesa batch layer with constants, immediate mode, matrices, shaders, textures and buffers; the ring-3 `gl`/`vk` script bindings are not part of 0.11.16 |
| Scheduler | Preemptive SMP scheduler: per-core run queues, 16-level multi-level feedback queue (dynamic priority, level-dependent quantum), aging against starvation, wake-up placement, work stealing and load balancing, per-task FPU/SSE state, stack overflow canary |
| Services | Service manager with priorities, dependencies, health checks and restarts (root fs, keyboard updater, mouse updater, USB hotplug, audio, shell) |
| Logging | Kernel logger with a 256 KiB ring buffer, `[timestamp] [level] [caller] message` format, per-output levels for buffer/UART (COM1)/screen, interrupt-driven COM1 output through a 128 KiB TX queue (IRQ4, synchronous fallback), `dmesg` and `log-dump` to a `.txt` file, last messages shown on the panic screen |
| Console | Interactive shell with its own console subsystem |
| Extras | A few built-in terminal games (3D cube, Tetris-like, 2048-like) |

## Component Stability

How reliable and stable each component is right now (scale: Bad < Normal < Good < Best):

| Component | Rating |
|---|---|
| TSC | Best |
| PIT | Best |
| RTC | Best |
| APIC (timer) | Best |
| HPET | Good/Best |
| xHCI | Good/Best |
| UHCI | Good |
| EHCI | Good |
| OHCI | Bad/Normal |
| ACPI | Normal/Good |
| NVMe | Good/Best |
| AHCI | Good |
| USB MSC | Good |
| ATA | Good |
| HDA | Good |
| AC97 | Good |
| USB Audio | Normal |
| GPU | Normal/Good |

> The kernel has been tested and runs well on real hardware, not just in emulators. That said, use on your own hardware is entirely at your own risk.

## Requirements

- `gcc`, `nasm`, `binutils`, `make`
- `xorriso`
- [`limine`](https://limine-bootloader.org) (expected by default at `/usr/share/limine`; version 10.8.5 is recommended)
- `qemu-system-x86_64` (to run without real hardware)
- OVMF firmware for UEFI testing (expected by default at `/usr/share/edk2/x64/OVMF.4m.fd`)
- `parted`, `dosfstools`, `exfatprogs`, `e2fsprogs` (only needed for building test disk images)

Paths to `limine` and OVMF are set at the top of the `Makefile` (`LIMINE_PATH`, `OVMF_PATH`) — adjust them for your distro if they live elsewhere.

## Building

```bash
make all           # build the kernel -> kernel.bin
make iso-limine    # bootable ISO -> LuOS_limine.iso
```

## Running in QEMU

```bash
make run-uefi      # QEMU, UEFI mode (OVMF)
make run-bios      # QEMU, BIOS mode
```

Targets for testing individual controllers:

```bash
make run-ahci-log     # AHCI + disk.img
make run-ata-log      # legacy PATA/IDE
make run-xhci-bios    # xHCI (USB 3.0) + virtual keyboard/mouse/disk
make run-xhci-uefi    # same, but UEFI
make run-uhci-bios    # UHCI (USB 1.1)
make run-ehci-bios    # EHCI (USB 2.0)
make run-ohci-bios    # OHCI (USB 1.1)
make run-audio-hda    # Intel HDA + codec, host sound through PulseAudio (AUDIO_BACKEND=pa)
make run-audio-ac97   # AC97
make run-audio-usb    # USB Audio Class 1 device on xHCI
make run-audio-all    # all three; AUDIO_BACKEND=wav,path=out.wav records to a file
```

## Filesystems

| Filesystem | Read | Write | Format (`mkfs`) | Notes |
|---|---|---|---|---|
| FAT12 / FAT16 / FAT32 | Yes | Yes | Yes | Long names in UTF-8, Windows lowercase flags for short names |
| exFAT | Yes | Yes | Yes | Allocation bitmap, FAT chains and contiguous files, VolumeDirty flag while mounted |
| ramfs | Yes | Yes | — | In-memory, contents are lost on unmount or reboot |
| ext2 / ext3 | Yes | Yes | Yes | Direct/indirect (1/2/3-level) block mapping, bitmap allocators with group placement, journal on ext3 volumes is ignored (volumes needing journal replay are rejected) |
| ext4 | Yes | No | No | |
| NTFS | Yes | No | No | Compressed and encrypted files are not supported |
| ISO9660 | Yes | No | No | Rock Ridge and Joliet names |
| tar / cpio (initrd) | Yes | No | No | ustar, GNU long names, pax, cpio newc |

Filesystem shell commands:

```
mount NAME [POINT]          # mount a disk or partition (auto-detects the filesystem)
mount ramfs POINT           # mount an empty in-memory filesystem
umount [POINT]
mkfs TYPE NAME [LABEL]      # format a disk or partition: fat, fat12, fat16, fat32, exfat, ext2, ext3
fs-test [DIR]               # write/read self-test, leaves a check set in DIR/fskeep
fs-sum [DIR]                # CRC32 and size of every file, written to the log
```

`mkfs fat` picks FAT12, FAT16 or FAT32 by size. A device cannot be formatted while it or any of its partitions is mounted. Formatting a partition also updates its MBR type; formatting a whole disk replaces its partition table.

### initrd

Any file passed as a Limine module becomes a RAM disk (`rd0`, `rd1`, ...), and an `rd*` device is preferred when the root filesystem is mounted automatically. The image can be a tar or cpio archive or an image of any supported filesystem (a FAT or exFAT image stays writable in RAM).

```bash
make iso-limine INITRD=initrd.tar
```

## Audio

```
play FILE.wav|DIR [DEV]     # background playback (a directory plays all its .wav files in order)
playing                     # (np) what is playing, from which directory, track N/M, time
stop / pause / resume       # player control, the shell stays usable while music plays
next / prev / loop [on|off] # skip in the directory, repeat the playlist
audio                       # list devices (* = default)
audio-beep [HZ] [MS] [DEV]  # test tone
audio-rec FILE.wav [SEC]    # record 48 kHz stereo
audio-vol [DEV] [0-100]     # volume, audio-mute [on|off], audio-default DEV
audio-info [DEV]            # codec widgets, pin configs, chosen paths, stream stats
audio-quirks                # quirk tables and what matched each device
```

Hardware workarounds are data in `src/drivers/Audio/quirks/` (pin config patches in FreeBSD syntax, verbs and coefficients in Linux syntax, GPIO, EAPD/VRef/sense flags, hooks).

## GPU

External cards are **not initialized by default**. To initialize one, run `gpu-init PATH`, where `PATH` is a firmware directory or a `.zip` (for example `/lib/firmware.zip`) — the path allows the Linux DRM driver to load its firmware and probe the card. Until a real card is bound, the monitor commands return an error instead of touching hardware, and `kmscube` / `vkkmv` render on the **CPU** — directly into the visible framebuffer (the boot Limine one, or the DRM console buffer when simpledrm has claimed it), with the console restored afterwards and ESC aborting mid-demo. The firmware console driver (simpledrm) does **not** count as an initialized stack: with only simpledrm bound the demos still take the CPU renderer.

Driver probes never freeze the shell: `gpu-init`, `gpu-reinit`, `gpu-bind`, `gpu-unbind` and the enumeration behind `gpu-devs` run in helper tasks with timeouts (probe 20 s, enumeration 3 s). A driver stuck on odd hardware is reported in the log and the shell stays alive.

### Scripting the GPU

The kernel exposes the Mesa batch layer through the `gpu` space (`client_open`, `call_gl`,
`call_vk`, batches and readback). The ring-3 script runtime of 0.11.16 does not expose the `gl` and
`vk` script libraries: the bindings and the `gfx_test` scripts are not available in this release.
The example below documents the API the kernel side provides and the bindings that are planned.

```lua
gl.start()
gl.open(256, 256)
gl.matrixMode(gl.PROJECTION); gl.perspective(45, 1, 0.1, 100)
gl.matrixMode(gl.MODELVIEW); gl.loadIdentity(); gl.translatef(0, 0, -4)
gl.clearColor(0.1, 0.2, 0.3, 1); gl.clear(gl.COLOR_BUFFER_BIT)
gl.begin(gl.TRIANGLES)
gl.color3f(1, 0, 0); gl.vertex2f(-0.6, -0.6)
gl.color3f(0, 1, 0); gl.vertex2f( 0.6, -0.6)
gl.color3f(0, 0, 1); gl.vertex2f( 0.0,  0.6)
gl.end()
gl.present()
gl.close()
```

The same calls are planned for MicroPython (`import gl`, `gl.start()` ...).

```
gpu-init PATH              # start the GPU stack (PATH = firmware dir or .zip)
gpu-devs / gpu-info [N]    # cards, bound drivers, DRM nodes
gpu-mons                   # monitors: connectors, modes, layout
gpu-mon-on N [MODE]        # enable monitor N (MODE index optional) - shows the mode screen
gpu-mon-mode N 1920x1080@60    # resolution and refresh rate (WxH[@HZ] or mode index)
gpu-mon-modes N            # list the modes of monitor N
gpu-mon-move N X Y         # position; gpu-mon-clone DST SRC; gpu-mon-layout
gpu-mon-bright N 0-100     # hardware luminance: matched panel backlight or external DDC/CI (VCP 0x10); no gamma fallback
gpu-mon-off N              # power monitor N off - it stays off (the console cannot re-light it)
gpu-bright [N VALUE]       # hardware panel backlight, if the driver registers one
kmscube / vkkmv [SEC DEV MON WxH]   # kernel-space cube demos; vblank-paced page flips on a GPU card, uncapped software rendering on the CPU framebuffer without the stack; after a demo the console reclaims its connector, like fbcon after kmscube on Linux
```

The demos default to the running Mesa host, including the dedicated software
renderer before `gpu-init`. An explicit device must match the selected render
device; a monitor must belong to that device. A conflicting owner is not
evicted. For the cold-boot graphics regression test, build the default tests
profile with `make iso-limine`, then run:

```sh
scripts/tests-gpu/run.sh
python3 scripts/test_rmi_route_host.py
python3 scripts/test_mesa_prime_host.py
python3 scripts/test_gpu_iso.py --iso LuOS_limine.iso --rmi --version 0.11.25
```

The last command boots that ISO (QEMU/SeaBIOS), sends the actual shell
commands before any GPU initialization, and checks guest frame counts,
visible cube pixels, return to the console and native RMI clients. It leaves
the serial log and framebuffer captures in `build/gpu-iso-test/`. Add
`--kms-route` to test the same ring-3 route query before and after explicit
GPU initialization on an emulated display. It does
not certify physical-card acceleration. See
[the native display route contract](userspace/rmi/MEDIA_ROUTE.md) and
[the 0.11.25 verification results](scripts/tests-gpu/RESULTS-0.11.25.md).

## Running on Real Hardware

Build the ISO with `make iso-limine`, then flash `LuOS_limine.iso` onto a USB drive. [USBImager](https://bztsrc.gitlab.io/usbimager/) is recommended — it writes the image byte-for-byte with no extra magic, and works the same way on Linux, Windows, and macOS.

## Cleaning Up

```bash
make clean
```

## Project Layout

```
src/
├── components/   # ACPI, PCI, memory management, interrupts, logger, panic
├── drivers/      # Storage, USB, Audio, Video, Input, Timer, Serial drivers
├── fs/           # FAT12/16/32, exFAT, ext4, NTFS, ISO9660, ramfs, tar/cpio archive implementations
└── kernel/       # core kernel, console, games
    ├── programs/ # service manager and system services
    ├── scheduler/# task scheduler
    └── smp/      # multiprocessing
lib/              # freestanding libc replacement (stdio, string, math, etc.)
include/          # freestanding headers (stdint, stddef, etc.)
userspace/        # test programs and the built-in filesystem builder (sysroot)
scripts/          # linker script and build helpers
```

## Future Plans

| Plan | Description |
|---|---|
| Network stack | Basic networking support |
| Core kernel idea | Implement the main userspace with an RMI connector |
| OHCI hardware testing | Buy a real OHCI device and test the driver against real hardware, not just emulation |

## RMI — Runtime Machine Interface (0.11.16)

`src/components/RMI` holds RMI, LuOS' bridge between executables of different kinds — Lua and MicroPython
scripts, C/C++ and Rust servants running in ring 3, and the kernel itself — and the only way user programs
talk to the kernel. Instead of a classic calling-convention ABI, programs share *spaces*: named collections
of typed variables, functions and events, each with an explicit access role (owner/private vs. public
read/write).

* `RMI_NAMED` spaces are compiled into the kernel and loaded by it at boot.
* `RMI_GLOBAL` spaces are named reservations created on demand (`scratch`, `audio.bus`).
* `RMI_FILE` spaces are described by a `.rmi` text file anywhere on a mounted filesystem. The kernel never
  loads them by itself: `rmi import /path/to/x.rmi` does, and the servant behind the space (a Lua or
  MicroPython script, or a static ELF built from C/C++/Rust) is started in ring 3 the first time something
  in the space is triggered.  Lua and MicroPython themselves are part of the ring-3 image
  `/rmi-script-servant`, built from `userspace/script` and **linked into the kernel image** as a
  byte array: the kernel copies it into a memfd and execs it from memory, so the interpreters do
  not depend on a file in a mounted filesystem.  The kernel hands the process the space and the
  script path, and every interpreter call — including the `lua`, `python` and `run` commands of the
  shell — is an RMI request answered by that process.

Named spaces in 0.11.16: `kernel`, `memory`, `power`, `time`, `console`, `display`, `fs`, `storage`, `pci`,
`usb`, `audio`, `gpu`, `keyboard`, `mouse`, `process`, `logger`, `scheduler`, `service`. Every space is
read-only by default; functions that change state carry `public_rw`, and raw kernel-only operations stay
`private`. File descriptors, process handles and audio routes are owned by the calling process and checked
on every call.

For native applications, use the protected [OpenGL SDK](userspace/rmi/GL_STANDARD.md),
[EGL window and context bindings](userspace/rmi/EGL_STANDARD.md), or
[managed Vulkan surfaces](userspace/rmi/VK_SURFACE.md) and their
[typed Vulkan adapters](userspace/rmi/VK_STANDARD.md). Software presentation
targets the boot framebuffer without probing a graphics card. Applications
remain ring-3 RMI programs. Khronos command names in the transport catalogue
are not a list of supported public functions. See also the
[registry inventory and test commands](userspace/rmi/GPU_PORTING.md).

The `gpu` space exposes the Mesa command layer: `client_open`, `call_gl` (`call_opengl_func`), `call_gl_int`, `call_vk` (`call_vulkan_func`),
`call_vk_raw` (`call_vulkan_func_raw`), `batch_begin`/`batch_gl`/`batch_vk`/`batch_flush`/`batch_result`, plus `gl_commands`,
`vk_commands`, `gl_sig`, `vk_sig` and `api_info`. GL and Vulkan arguments travel as typed records in
`args:bytes` (`int`, `float`, `double`, input bytes, output size, NULL); a Vulkan payload can also be
passed raw with its pointer map. The C and Rust libraries wrap this into typed helpers.

Every language consumes `.rmi` through its root library: `userspace/script/lua/luos_rmi.c` (Lua),
`userspace/script/micropython/modrmi.c` (MicroPython), `userspace/rmi/libc` (C/C++, ring 3, a freestanding libc
with `math`, `ctype`, `stdio`, `stdlib`, `string`, `time` and `unistd`) and `userspace/rmi/rust` (Rust,
`no_std` + `alloc` with `console`, `fs`, `io`, `process`, `time`, `input`, `gpu`, `audio`, `usb`, `storage`,
`pci`, `logger`, `scheduler` and `service` modules). Event subscriptions are part of every binding;
shared memory buffers and asynchronous calls are available in Lua and in the C library, while the
MicroPython module has the typed space modules but not the generic `buffer`/`call_async` API.

### Script libraries for the kernel spaces

Next to the generic `rmi.call(space, "symbol", ...)` and `rmi.get(space, "name")`, both interpreters have one
typed module per kernel space with the functions the Rust crate has: `rmi.<space>.<function>()` in Lua (the
global `rmi` table) and in MicroPython (`import rmi`). The modules are generated from a single table,
`include/rmi_script_wraps.h`, and forward arguments and results unchanged (binary arguments are
`rmi.bytes(...)` in Lua and `bytes` in MicroPython). Variables of a space are zero-argument functions
(`rmi.mouse.x()`), a function without a result returns `true` / `True`, and an RMI error is
`nil, "message (code)"` in Lua and a `RuntimeError` in MicroPython. The C column names the symbol to pass to
`rmi_call(rmi_import(RMI_NAMED, "<space>"), "<symbol>", ...)`; "—" means that library has no typed helper for the space
(the generic call is always available). Events of a space (`power` `shutdown`, `keyboard` `key`, `usb`
`device_added`, ...) are subscribed with the generic `rmi.subscribe(space, "event", fn)`.

| Space | Rust (`rmi::`) | C symbol | Lua and MicroPython (`rmi.<space>.`) |
| --- | --- | --- | --- |
| process | `process::{id, spawn, wait, kill, exit}`, `Command` | `spawn`, `kill`, `wait`, `exit`, `list`, `info`, `self` | `spawn(path, args)`, `kill(pid)`, `wait(pid)`, `exit(code)`, `list()`, `info(pid)`, `self()`, `pid()`, `count()` |
| scheduler | `scheduler::{tasks, cores, ticks, snapshot, core_info, yield_now}` | `snapshot`, `core_info`, `yield` | `snapshot()`, `core_info(core)`, `yield()`, `tasks()`, `cores()`, `ticks()` |
| fs | `fs::{read, read_to_string, write, remove_file, remove_dir, create_dir, create_dir_all, rename, copy, read_dir, metadata, current_dir}`, `OpenOptions`, `File` | `open`, `close`, `read`, `write`, `lseek`, `stat`, `list`, `unlink`, `rmdir`, `mkdir`, `rename`, `truncate`, `ftruncate`, `getcwd`, `chdir`, `mounts`, `mount`, `umount` | the same names: `open(path, flags, mode)`, `read(fd, len)`, `write(fd, bytes)`, `lseek(fd, off, whence)`, `stat(path)`, `unlink(path)`, `rename(from, to)`, `getcwd()`, `chdir(path)`, `mounts()` ...; plus `read_file(path)`, `write_file(path, data)`, `listdir(path)` and the flags `O_RDONLY` ... `O_DIRECTORY` |
| console | `console::stdout()`, `Stdout::{write, write_bytes, clear, width, height, size, set_resolution, set_cursor}` | `write`, `clear`, `width`, `height`, `resolution`, `set_resolution`, `cursor` | `write(text)`, `clear()`, `width()`, `height()`, `resolution()`, `set_resolution(w, h)`, `cursor(visible)` |
| display | — | `info`, `set_resolution`, `clear`, `blit`, `width`, `height`, `pitch`, `headless` | `info()`, `set_resolution(w, h)`, `clear()`, `blit(x, y, w, h, scale, pixels)`, `width()`, `height()`, `pitch()`, `headless()` |
| gpu | `gpu::{devices, monitors}`, `Client::{open, call_gl, call_gl_int, call_vk, call_vk_raw, batch_begin, batch_gl, batch_vk, batch_flush, batch_result, read_pixels, gl_commands, vk_commands, gl_sig, vk_sig, api_info}` | `devices`, `monitors`, `monitor`, `modes`, `set_mode`, `set_mode_wh`, `enable`, `disable`, `brightness`, `move`, `layout_auto`, `clone`, `start_stack`, `stack_status`, `drivers`, `client_open`, `client_close`, `call_gl`, `call_gl_int`, `call_vk`, `call_vk_raw`, `batch_begin`, `batch_gl`, `batch_vk`, `batch_flush`, `batch_result`, `read_pixels`, `gl_commands`, `vk_commands`, `gl_sig`, `vk_sig`, `api_info` | `devices()`, `monitors()`, `monitor(i)`, `modes(i)`, `set_mode(i, mode)`, `set_mode_wh(i, w, h, hz)`, `enable(i, mode)`, `disable(i)`, `brightness(i, percent)`, `move(i, x, y)`, `layout_auto()`, `clone(dst, src)`, `start_stack()`, `stack_status()`, `drivers()`, `client_open(dev, api)`, `client_close(client)`, `call_gl(client, name, args)`, `call_gl_int`, `call_vk`, `call_vk_raw`, `batch_begin(client)`, `batch_gl`, `batch_vk`, `batch_flush(client, timeout)`, `batch_result(client, index)`, `read_pixels(client, x, y, w, h)`, `gl_commands()`, `vk_commands()`, `gl_sig(name)`, `vk_sig(name)`, `api_info()`; the drawing helpers of the Rust `Client` (`clear_color`, `viewport`, `draw_arrays` ...) correspond to the `gl` library |
| keyboard | `input::{key_event, has_key, pressed, key_char, set_leds, keyboard_state, key, keyboard_type}` | `get_key`, `key_event`, `pressed`, `pressed_mask`, `hid_pressed_mask`, `char`, `set_leds`, `state` | `get_key()`, `key_event()`, `pressed(scancode)`, `pressed_mask()`, `hid_pressed_mask()`, `char(scancode)`, `set_leds(caps, num, scroll)`, `state()`, `has_key()` |
| mouse | `input::{mouse_state, mouse_x, mouse_y, mouse_wheel, mouse_left, mouse_right, mouse_middle, mouse_reset, mouse, mouse_type}` | `state`, `reset`, `take`, `type` | `x()`, `y()`, `wheel()`, `left()`, `right()`, `middle()`, `state()`, `reset()`, `take()`, `type()` |
| audio | `audio::{device_count, default_device, route_mask, devices, device, volume, set_volume, mute, set_mute, tone, route_add, route_remove, route_reset, open, write, start, stop, drain}` | the same names | the same names: `open(dev, dir, rate, channels)`, `write(dev, bytes)`, `start(dev, dir)`, `stop(dev, dir)`, `drain(dev, timeout)`, `tone(dev, freq, ms, amp)`, `volume(dev, dir)`, `set_volume(dev, dir, value)`, `mute(dev, dir)`, `set_mute(dev, dir, value)`, `route_add(dev)`, `route_remove(dev)`, `route_reset()`, `set_output_mode(dev, mode)`, `devices()`, `device(i)` |
| time | `time::{uptime_ms, monotonic_ns, realtime_ns, sleep_ms, sleep_ns, yield_now, date}` | `date`, `clock`, `sleep_ms`, `sleep_ns`, `yield` | `uptime_ms()`, `monotonic_ns()`, `realtime_ns()`, `sleep(ms)`, `sleep_ms(ms)`, `sleep_ns(ns)`, `yield()`, `date()`, `clock()` |
| logger | `logger::{buffer_used, messages, dropped, dump, log, set_level, level_name}` | the same names | `dump(count)`, `log(level, message)`, `set_level(output, level)`, `level_name(level)`, `buffer_used()`, `messages()`, `dropped()` |
| memory | `mem::heap_used` | `alloc`, `free`, `page_alloc`, `page_free` | `heap_used()`, `heap_total()`, `heap_mapped()`, `heap_grow_count()`, `total_bytes()`, `free_bytes()`, `used_bytes()`, `total_pages()`, `free_pages()`, `page_size()`, `alloc(size)`, `free(addr)`, `page_alloc(count)`, `page_free(phys, count)` |
| pci | `pci::{count, devices, device, bars, config_read}` | the same names | `count()`, `devices()`, `device(i)`, `bars(i)`, `config_read(i, offset)` |
| usb | `usb::{device_count, devices, device, rescan}` | the same names | `device_count()`, `devices()`, `device(i)`, `rescan()` |
| storage | `storage::{count, devices, info, read, write, flush}` | the same names | `count()`, `devices()`, `info(i)`, `read(i, lba, count)` (returns bytes), `write(i, lba, bytes)`, `flush(i)` |
| power | — | `shutdown`, `reboot` | `can_shutdown()`, `can_reboot()`, `shutdown(reason)`, `reboot(reason)` |
| service | `service::{count, list, state, start, stop, restart}` | the same names | `count()`, `list()`, `state(name)`, `start(name)`, `stop(name)`, `restart(name)` |
| kernel | — | `version`, `cpu_vendor`, `time`, `print`, `log`, `sleep`, `yield` | `version()`, `uptime_ms()`, `cpu_vendor()`, `time()`, `print(...)`, `log(...)`, `sleep(ms)`, `yield()`, `name()` |
| any space | root library (`call`) | `rmi_call` | `rmi.call(space, "symbol", args...)` |

`storage.read`, `storage.write`, `power.shutdown` and `power.reboot` are private to the kernel: the
typed modules and the Rust crate name them, but a ring-3 caller receives `access denied`.

A short smoke script for these modules ships with the `tests` initfs profile (`userspace/gfx/`):
`run /rmi_smoke.lua` and `run /rmi_smoke.py`. It only reads state (own process, process list, uptime, working
directory, root listing, console and display size), so it is safe to run in a running system.

For a bounded, point-to-point byte FIFO between two native RMI processes, see
[Native RMI byte streams](userspace/rmi/STREAM.md). The same guide includes a zero-copy shared-slot example with explicit writer/reader acknowledgement. Existing events remain notifications, not a lossless byte transport.

`keyboard.hid_pressed_mask()` returns 32 bytes of physical keyboard state, merged across connected PS/2 and USB keyboards, without consuming console events. Bit `usage & 7` of byte `usage >> 3` represents a Keyboard/Keypad (HID page 0x07) usage, including separate left and right modifiers at 0xe0–0xe7. The existing 16-byte `pressed_mask()` retains its raw scancode behavior.

The Linux syscall ABI is reserved for the Mesa/GPU stack. Every other ring-3 program is spawned with the RMI
ABI: its only syscall is the RMI doorbell (`0x4C554F53`, "LUOS" in hex); Linux syscall numbers return
`ENOSYS`. RMI binaries are static ELF files without a `PT_INTERP`; `rmi exec PATH [ARGS...]` runs one, and a
`.rmi` manifest starts one through `@binary`.

Shell: `rmi`, `rmi list`, `rmi info <space>`, `rmi import <file.rmi>`, `rmi call <space> <fn> [args]`,
`rmi exec <binary> [args...]`, `rmi selftest`.

## License

Mixed: the code written for LuOS is MIT, the Linux code under `linux/upstream/` is GPL-2.0, and the bundled third-party components keep their licenses — see [LICENSE](LICENSE) and [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md). Note that compiling the project turns the result into a derivative of the GPL Linux code: while the source files keep their own licenses, the compiled kernel as a whole is covered by GPL-2.0.
