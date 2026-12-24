# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

NPROC := $(shell nproc 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)

ifeq ($(filter -j%,$(MAKEFLAGS)),)
MAKEFLAGS += -j$(NPROC)
endif

PROJECT_NAME = LuOS
KERNEL = kernel.bin
ISO_LIMINE = $(PROJECT_NAME)_limine.iso
INITRD ?=

CC = gcc
LD = ld
OBJCOPY = objcopy
AS = nasm

SCRIPT_DIR = userspace/script
SCRIPT_RUNTIME = $(SCRIPT_DIR)/rmi-script-servant

LIMINE_PATH ?= /usr/share/limine
OVMF_PATH ?= /usr/share/edk2/x64/OVMF.4m.fd
GCC_INCLUDE = $(shell $(CC) -print-file-name=include)

DEPFLAGS = -MMD -MP

CFLAGS_BASE = -m64 -ffreestanding -O2 -Wall -Wextra \
        -nostdlib -nostdinc -fno-builtin \
        -fno-stack-protector -fno-pie -fno-pic \
        -mno-red-zone -mcmodel=kernel \
        -fno-tree-loop-distribute-patterns \
        -I./include -I./src -I./lib \
        -I$(GCC_INCLUDE)

CFLAGS = $(CFLAGS_BASE) \
        -mno-sse -mno-sse2 -mno-mmx -mno-80387

CFLAGS_MATH = $(CFLAGS_BASE) \
        -msse -msse2 -mno-mmx

ASFLAGS = -f elf64

LDFLAGS = -m elf_x86_64 -T scripts/linker.ld -nostdlib -z max-page-size=0x1000 -static

LIBGCC = $(shell $(CC) $(CFLAGS_BASE) -print-libgcc-file-name)

SRC_DIR = src
LIB_DIR = lib
BUILD_DIR = build
ISO_DIR_LIMINE = isodir_limine

C_SOURCES   = $(shell find src lib -name '*.c')
C_OBJECTS   = $(patsubst %.c, $(BUILD_DIR)/%.o, $(C_SOURCES))

ASM_SOURCES = $(shell find src lib -name '*.asm')
ASM_OBJECTS = $(patsubst %.asm, $(BUILD_DIR)/%.o, $(ASM_SOURCES))

MATH_SOURCES = lib/math.c src/kernel/math_test.c \
        src/drivers/Video/limine_video_driver.c \
        src/drivers/GPU/gpu_core.c \
        src/drivers/GPU/gpu_demo_gl.c \
        src/drivers/GPU/gpu_demo_vk.c \
        src/drivers/GPU/gfx_lib.c \
        lib/stdlib.c lib/time.c src/kernel/libc_test.c \
        lib/dtoa.c lib/stdio.c src/kernel/games.c \
        $(shell find src/components/RMI -name '*.c') \
        src/kernel/programs/shell_rmi.c

MATH_OBJECTS   = $(patsubst %.c, $(BUILD_DIR)/%.o, $(MATH_SOURCES))
NORMAL_OBJECTS = $(filter-out $(MATH_OBJECTS), $(C_OBJECTS))

OBJECTS = $(NORMAL_OBJECTS) $(MATH_OBJECTS) $(ASM_OBJECTS)

.PHONY: initfs initfs-clean gpu-firmware gpu-firmware-zip vbios-dump vbios-list
.PHONY: all clean run-uefi run-uefi-smp run-bios iso-limine help \
        run-uhci-bios run-ehci-bios run-ohci-bios \
        run-audio-hda run-audio-ac97 run-audio-usb run-audio-all \
        run-xhci-bios run-xhci-uefi run-xhci-log \
        run-uhci-log run-ehci-log run-ohci-log \
        run-ata-log run-stress-log

AHCI_LOG       = ahci_trace.log
AHCI_QEMU_LOG  = qemu_debug_ahci.log
DISK_IMG       = disk.img
NVME_DISK_IMG  = nvme_disk.img
DISK_SIZE      = 512M

STRESS_DISK_SIZE = 32M
DISK_AHCI = disk_ahci.img
DISK_XHCI = disk_xhci.img
DISK_EHCI = disk_ehci.img
DISK_UHCI = disk_uhci.img
DISK_OHCI = disk_ohci.img

STRESS_DISKS = $(DISK_AHCI) $(DISK_XHCI) $(DISK_EHCI) $(DISK_UHCI) $(DISK_OHCI)

$(DISK_IMG) $(NVME_DISK_IMG):
	@set -e; \
	IMG="$@"; \
	SIZE="$(DISK_SIZE)"; \
	echo "[IMG] Creating $$IMG ($$SIZE) with GPT: p1=FAT32 p2=exFAT p3=ext4..."; \
	rm -f "$$IMG"; \
	truncate -s "$$SIZE" "$$IMG"; \
	parted -s "$$IMG" -- \
		mklabel gpt \
		mkpart primary fat32 1MiB 35% \
		mkpart primary 35% 68% \
		mkpart primary ext4 68% 100% \
		set 1 boot on; \
	LOOPDEV=$$(sudo losetup -fP --show "$$IMG"); \
	echo "[IMG] loop device: $$LOOPDEV"; \
	sudo partprobe "$$LOOPDEV" >/dev/null 2>&1 || true; \
	udevadm settle 2>/dev/null || sleep 0.5; \
	sudo mkfs.vfat -F32 -n LUOSFAT "$${LOOPDEV}p1" >/dev/null; \
	if command -v mkfs.exfat >/dev/null 2>&1; then \
		sudo mkfs.exfat -n LUOSEXFAT "$${LOOPDEV}p2" >/dev/null; \
	else \
		echo "[WARN] mkfs.exfat not found (exfatprogs/exfat-utils package) - partition 2 will have no filesystem"; \
	fi; \
	sudo mkfs.ext4 -q -F -L LUOSEXT4 "$${LOOPDEV}p3"; \
	sudo losetup -d "$$LOOPDEV"; \
	echo "[IMG] $$IMG ready: p1=FAT32(EFI) p2=exFAT p3=ext4"

$(STRESS_DISKS):
	@echo "[IMG] Creating $@ ($(STRESS_DISK_SIZE) FAT32)..."
	@rm -f $@
	@truncate -s $(STRESS_DISK_SIZE) $@
	@mkfs.vfat -F32 -n STRESS $@ >/dev/null
	@echo "[IMG] $@ ready"

all: $(BUILD_DIR) $(KERNEL)

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: %.asm
	@mkdir -p $(dir $@)
	@echo "[AS]  Assembling $<..."
	@$(AS) $(ASFLAGS) $< -o $@

$(MATH_OBJECTS): $(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	@echo "[CC]  Compiling (SSE2) $<..."
	@$(CC) $(CFLAGS_MATH) $(DEPFLAGS) -c $< -o $@

.PHONY: FORCE
FORCE:

$(NORMAL_OBJECTS): $(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	@echo "[CC]  Compiling $<..."
	@$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

-include $(OBJECTS:.o=.d)

include linux/linux.mk

INITFS_PROFILE ?= tests
INITFS_FIRMWARE ?= none
INITFS_FW_TAG = $(subst $(eval) ,-,$(strip $(filter-out none,$(INITFS_FIRMWARE))))
INITFS_DEFAULT = userspace/sysroot/build/luos-initfs-$(INITFS_PROFILE)$(if $(INITFS_FW_TAG),-$(INITFS_FW_TAG)).img
INITFS ?= $(INITFS_DEFAULT)
INITFS_OBJ = $(BUILD_DIR)/initfs_blob.o
SCRIPT_IMAGE_C = $(BUILD_DIR)/script_image.c
SCRIPT_IMAGE_OBJ = $(BUILD_DIR)/script_image.o
INITFS_EXTRA = --extra examples/rmi/rootfs $(if $(filter tests,$(INITFS_PROFILE)),--extra-bin userspace/tests/bin --extra-bin userspace/drm/bin --extra userspace/gfx)
ifeq ($(INITFS),none)
INITFS_BLOB = $(BUILD_DIR)/initfs/empty.img
else
INITFS_BLOB = $(INITFS)
endif

GPU_FIRMWARE_ROOT = userspace/sysroot/build/firmware
GPU_FIRMWARE_ZIP = LuOS_gpu_firmware.zip
VBIOS_DIR ?= userspace/sysroot/vbios
VBIOS_FILES = $(wildcard $(VBIOS_DIR)/*.rom $(VBIOS_DIR)/*.bin $(VBIOS_DIR)/*.vbios)
GPU_FIRMWARE_DEPS = userspace/sysroot/mkfirmware.py userspace/sysroot/vbios.py $(VBIOS_FILES)

$(GPU_FIRMWARE_ZIP): $(GPU_FIRMWARE_DEPS)
	@echo "[FS]  GPU firmware (amdgpu, i915, nvidia from Ubuntu's linux-firmware + $(words $(VBIOS_FILES)) AMD VBIOS file(s)) -> $(GPU_FIRMWARE_ROOT)"
	@python3 userspace/sysroot/mkfirmware.py $(GPU_FIRMWARE_ROOT) --vbios $(VBIOS_DIR) --zip $@

gpu-firmware gpu-firmware-zip: $(GPU_FIRMWARE_ZIP)

vbios-dump:
	@echo "[FS]  Saving this machine's AMD VBIOS (ACPI VFCT, amdgpu debugfs) into $(VBIOS_DIR)"
	@sudo python3 userspace/sysroot/vbios.py dump $(VBIOS_DIR)
	@sudo chown -R $(shell id -u):$(shell id -g) $(VBIOS_DIR)

vbios-list:
	@python3 userspace/sysroot/vbios.py list $(VBIOS_DIR)

RMI_LIBC = userspace/rmi/libc/librmi.a
RMI_HELLO = examples/rmi/rootfs/hello
RMI_SCANOUT = examples/rmi/rootfs/scanout_triangle
RMI_SURFACES = $(addprefix examples/rmi/rootfs/,gl_surface_triangle vk_surface vk_surface_draw vk_surface_ir)
RMI_GL_VK_TESTS = egl_standard_test gl_standard_test gpu_surface_ownership_test gpu_route_test \
                   vk_surface_draw_indexed vk_surface_draw_indexed_variants vk_surface_draw_indexed_standard \
                   vk_physical_query_test vk_device_resources_test vk_transfer_contract \
                   vk_descriptor_test vk_uniform_draw_test vk_sync_test
ifeq ($(INITFS_PROFILE),tests)
RMI_SURFACES += $(addprefix examples/rmi/rootfs/,$(RMI_GL_VK_TESTS))
endif
RMI_SERVANT = examples/rmi/rootfs/rmi-script-servant

$(RMI_LIBC): FORCE
	@$(MAKE) -C userspace/rmi/libc

$(RMI_HELLO): userspace/rmi/examples/hello.c $(RMI_LIBC)
	@$(MAKE) -C userspace/rmi/examples hello
	@cp userspace/rmi/examples/hello $@

$(RMI_SCANOUT): userspace/rmi/examples/scanout_triangle.c $(RMI_LIBC)
	@$(MAKE) -C userspace/rmi/examples scanout_triangle
	@cp userspace/rmi/examples/scanout_triangle $@

$(RMI_SURFACES): examples/rmi/rootfs/%: userspace/rmi/examples/%.c $(RMI_LIBC) userspace/rmi/libc/include/rmi/media_route.h $(wildcard userspace/rmi/libc/include/rmi/vk_*.h userspace/rmi/libc/include/rmi/gl_*.h userspace/rmi/libc/include/rmi/egl_*.h userspace/rmi/libc/include/vulkan/*.h userspace/rmi/libc/include/vk_video/*.h userspace/rmi/tests/vk_spirv/*.h)
	@$(MAKE) -C userspace/rmi/examples $*
	@cp userspace/rmi/examples/$* $@

# The ring-3 script runtime: Lua and MicroPython live here, not in the
# kernel.  The kernel starts it for every lua/python command and for every
# script space; without it in the built-in filesystem scripts cannot run.
$(RMI_SERVANT): $(SCRIPT_RUNTIME)
	@cp $< $@

$(SCRIPT_RUNTIME): FORCE
	@$(MAKE) -C $(SCRIPT_DIR)

$(INITFS_DEFAULT): userspace/sysroot/mkinitfs.py userspace/sysroot/vbios.py userspace/sysroot/firmware.list userspace/mesa/mesa_host.c userspace/mesa/LICENSE-SPIRV-Tools $(VBIOS_FILES) $(RMI_HELLO) $(RMI_SERVANT) $(RMI_SCANOUT) $(RMI_SURFACES)
	@mkdir -p $(dir $@)
	@echo "[FS]  Built-in filesystem ($(INITFS_PROFILE), firmware: $(or $(INITFS_FW_TAG),none)) from Ubuntu packages -> $@"
	@echo "[FS]  Firmware groups are packed into one compressed /lib/firmware.zip in the image, read on the fly"
	@python3 userspace/sysroot/mkinitfs.py $@ --profile $(INITFS_PROFILE) --firmware "$(or $(strip $(filter-out none,$(INITFS_FIRMWARE))),none)" --vbios $(VBIOS_DIR) $(INITFS_EXTRA)

$(BUILD_DIR)/initfs/empty.img:
	@mkdir -p $(dir $@)
	@: > $@

# The ring-3 script runtime (Lua + MicroPython) is linked into the kernel
# image as a byte array: the kernel starts it from memory, so the shell and
# the .rmi script spaces work even when no filesystem is mounted and the
# built-in filesystem has no /rmi-script-servant.
$(SCRIPT_IMAGE_C): $(SCRIPT_RUNTIME) scripts/bin2c.py
	@mkdir -p $(dir $@)
	@echo "[BIN] Embedding $<..."
	@python3 scripts/bin2c.py $< $@ rmi_script_image

$(SCRIPT_IMAGE_OBJ): $(SCRIPT_IMAGE_C)
	@mkdir -p $(dir $@)
	@echo "[CC]  Compiling $<..."
	@$(CC) $(CFLAGS) $(DEPFLAGS) -c $< -o $@

$(INITFS_OBJ): $(INITFS_BLOB)
	@echo "[AS]  Embedding $<..."
	@printf 'section .initfs progbits alloc noexec nowrite align=4096\nincbin "%s"\nsection .note.GNU-stack noalloc noexec nowrite progbits\n' "$(abspath $<)" > $(BUILD_DIR)/initfs_blob.asm
	@$(AS) $(ASFLAGS) $(BUILD_DIR)/initfs_blob.asm -o $@

initfs: $(INITFS_BLOB)

initfs-clean:
	@rm -rf userspace/sysroot/build

$(KERNEL): $(OBJECTS) $(LINUX_OBJ) $(INITFS_OBJ) $(SCRIPT_IMAGE_OBJ)
	@echo "[LD]  Linking kernel..."
	@$(LD) $(LDFLAGS) -o $@ $(OBJECTS) $(LINUX_OBJ) $(INITFS_OBJ) $(SCRIPT_IMAGE_OBJ) $(LIBGCC)
	@echo "Kernel built: $(KERNEL)"

run-uefi: iso-limine
	@echo "[QEMU] Running with graphics + QEMU monitor + CPU debug output (PS/2 input)..."
	@echo "[HOTKEYS] Ctrl+Alt+2 = switch to monitor"
	@echo "[HOTKEYS] Ctrl+Alt+1 = switch back to display"
	@echo "[HOTKEYS] Ctrl+Alt+G = release mouse/keyboard"
	@echo "[DEBUG] CPU debug output in console, system display in window"
	@echo "[INFO] Full debug log saved to qemu_debug.log"
	@if [ ! -f "$(OVMF_PATH)" ]; then \
		echo "[ERR] OVMF not found at $(OVMF_PATH)! Install edk2-ovmf."; \
		exit 1; \
	fi
	qemu-system-x86_64 \
		-machine q35 \
		-bios $(OVMF_PATH) \
		-cdrom $(ISO_LIMINE) \
		-m 1024M \
		-boot d \
		-serial stdio \
		-d guest_errors,unimp,int \
		-D qemu_debug.log \
		-no-reboot \
		-k en-us \
		-nodefaults \
		-vga std

SMP_LOG     = qemu_smp_trace.log
SMP_DBG_LOG = qemu_smp_debug.log
SMP_GDB_PORT = 1234

run-uefi-smp: iso-limine
	@echo "[QEMU SMP DEBUG] Running with 4 cores in UEFI mode (TCG, NO KVM)..."
	@echo "[QEMU SMP DEBUG] GDB: gdb your_kernel.elf -ex 'target remote :$(SMP_GDB_PORT)'"
	@if [ ! -f "$(OVMF_PATH)" ]; then \
		echo "[ERR] OVMF not found at $(OVMF_PATH)!"; \
		exit 1; \
	fi
	@rm -f $(SMP_LOG) $(SMP_DBG_LOG)
	qemu-system-x86_64 \
		-machine q35,accel=tcg \
		-bios $(OVMF_PATH) \
		-cdrom $(ISO_LIMINE) \
		-m 2048M \
		-cpu qemu64,+x2apic \
		-smp 4,sockets=1,cores=4,threads=1 \
		-boot d \
		-serial mon:stdio \
		-trace "apic*" \
		-d int,pcall,mmu,cpu_reset,guest_errors,unimp \
		-D $(SMP_DBG_LOG) \
		-no-reboot \
		-gdb tcp::$(SMP_GDB_PORT) \
		-k en-us \
		-nodefaults \
		-vga std \
		2>$(SMP_LOG)
	@echo "[QEMU SMP DEBUG] Logs: $(SMP_DBG_LOG) | $(SMP_LOG)"

run-bios: iso-limine
	@echo "[QEMU] Running in BIOS mode (CPU: 2GHz, PS/2 input)..."
	qemu-system-x86_64 \
		-rtc base=localtime,clock=host \
		-cdrom $(ISO_LIMINE) \
		-m 1024M \
		-cpu qemu64,tsc-frequency=2000000000 \
		-smp 1 \
		-serial stdio \
		-k en-us \
		-nodefaults \
		-vga std

XHCI_UEFI_LOG    = xhci_uefi_trace.log
XHCI_UEFI_DBG    = qemu_debug_xhci_uefi.log
XHCI_BIOS_LOG    = xhci_bios_trace.log
XHCI_BIOS_DBG    = qemu_debug_xhci_bios.log

run-xhci-uefi: iso-limine $(DISK_IMG)
	@echo "[xHCI UEFI] NEC xHCI + virtual usb-kbd + usb-mouse + usb-storage (UEFI/OVMF)"
	@echo "[xHCI UEFI] NOTE: OVMF maps xHCI BAR above 4GB!"
	@if [ ! -f "$(OVMF_PATH)" ]; then echo "[ERR] OVMF not found!"; exit 1; fi
	@rm -f $(XHCI_UEFI_LOG) $(XHCI_UEFI_DBG); \
	qemu-system-x86_64 \
		-machine q35 \
		-bios $(OVMF_PATH) \
		-cdrom $(ISO_LIMINE) \
		-m 1024M \
		-cpu host \
		-enable-kvm \
		-device qemu-xhci,id=xhci \
		-drive file=$(DISK_IMG),if=none,format=raw,id=usbdisk0 \
		-device usb-kbd,bus=xhci.0 \
		-device usb-mouse,bus=xhci.0 \
		-device usb-storage,drive=usbdisk0,bus=xhci.0 \
		-boot d \
		-serial stdio \
		-trace "usb_xhci_*" \
		-d guest_errors,unimp \
		-D $(XHCI_UEFI_DBG) \
		-no-reboot \
		2>$(XHCI_UEFI_LOG)
	@echo "[xHCI UEFI] Done. Traces -> $(XHCI_UEFI_LOG) | QEMU log -> $(XHCI_UEFI_DBG)"

run-xhci-bios: iso-limine $(DISK_IMG)
	@echo "[xHCI BIOS] NEC xHCI + virtual usb-kbd + usb-mouse + usb-storage (BIOS/SeaBIOS)"
	@rm -f $(XHCI_BIOS_LOG) $(XHCI_BIOS_DBG)
	qemu-system-x86_64 \
		-machine q35 \
		-cdrom $(ISO_LIMINE) \
		-m 1024M \
		-cpu host \
		-enable-kvm \
		-device nec-usb-xhci,id=xhci,streams=on \
		-drive file=$(DISK_IMG),if=none,format=raw,id=usbdisk0 \
		-device usb-kbd,bus=xhci.0 \
		-device usb-mouse,bus=xhci.0 \
		-device usb-storage,drive=usbdisk0,bus=xhci.0 \
		-boot d \
		-serial stdio \
		-vga std \
		-trace "usb_xhci_*" \
		-d guest_errors,unimp \
		-D $(XHCI_BIOS_DBG) \
		-no-reboot 2>$(XHCI_BIOS_LOG)
	@echo "[xHCI BIOS] Done. Traces -> $(XHCI_BIOS_LOG) | QEMU log -> $(XHCI_BIOS_DBG)"

run-xhci-log: run-xhci-bios

run-bios-2ghz: iso-limine
	@echo "[QEMU] Running in BIOS mode (CPU: 2GHz, TCG)..."
	qemu-system-x86_64 \
		-rtc base=localtime,clock=host \
		-cdrom $(ISO_LIMINE) \
		-m 1024M \
		-cpu qemu64,tsc-frequency=2000000000 \
		-accel tcg \
		-smp 1 \
		-serial stdio \
		-device isa-debug-exit,iobase=0xf4,iosize=0x04

UHCI_LOG       = uhci_trace.log
UHCI_DBG_LOG   = qemu_debug_uhci.log
EHCI_LOG       = ehci_trace.log
EHCI_DBG_LOG   = qemu_debug_ehci.log
OHCI_LOG       = ohci_trace.log
OHCI_DBG_LOG   = qemu_debug_ohci.log

run-uhci-bios: iso-limine $(DISK_IMG)
	@echo "[UHCI BIOS] USB 1.1 controller (PIIX4 built-in), emulated usb-kbd + usb-mouse + usb-storage"
	@echo "[UHCI BIOS] Machine: pc,usb=on — built-in UHCI (usb-bus.0, 2 ports) + second UHCI for disk"
	@rm -f $(UHCI_LOG) $(UHCI_DBG_LOG); \
	qemu-system-x86_64 \
		-machine pc,usb=on \
		-cdrom $(ISO_LIMINE) \
		-m 1024M \
		-cpu host \
		-enable-kvm \
		-device piix4-usb-uhci,id=uhci2 \
		-drive file=$(DISK_IMG),if=none,format=raw,id=usbdisk0 \
		-device usb-kbd,bus=usb-bus.0,port=1 \
		-device usb-mouse,bus=usb-bus.0,port=2 \
		-device usb-storage,drive=usbdisk0,bus=uhci2.0,port=1 \
		-boot d \
		-serial stdio \
		-trace "usb_uhci_*" \
		-d guest_errors,unimp \
		-D $(UHCI_DBG_LOG) \
		-no-reboot \
		2>$(UHCI_LOG)
	@echo "[UHCI BIOS] Done. Traces -> $(UHCI_LOG) | QEMU log -> $(UHCI_DBG_LOG)"

run-ehci-bios: iso-limine $(DISK_IMG)
	@echo "[EHCI BIOS] USB 2.0 controller (EHCI + companion UHCI), emulated usb-kbd + usb-mouse + usb-storage"
	@echo "[EHCI BIOS] EHCI MMIO BAR mapped below 4GB by SeaBIOS"
	@rm -f $(EHCI_LOG) $(EHCI_DBG_LOG); \
	qemu-system-x86_64 \
		-machine pc \
		-cdrom $(ISO_LIMINE) \
		-m 1024M \
		-cpu host \
		-enable-kvm \
		-device usb-ehci,id=ehci \
		-drive file=$(DISK_IMG),if=none,format=raw,id=usbdisk0 \
		-device usb-kbd \
		-device usb-mouse \
		-device usb-storage,drive=usbdisk0,bus=ehci.0 \
		-boot d \
		-serial stdio \
		-trace "usb_ehci_*" \
		-d guest_errors,unimp \
		-D $(EHCI_DBG_LOG) \
		-no-reboot \
		2>$(EHCI_LOG)
	@echo "[EHCI BIOS] Done. Traces -> $(EHCI_LOG) | QEMU log -> $(EHCI_DBG_LOG)"

run-ohci-bios: iso-limine $(DISK_IMG)
	@echo "[OHCI BIOS] USB 1.1 controller (PCI OHCI), emulated usb-kbd + usb-mouse + usb-storage"
	@echo "[OHCI BIOS] OHCI PCI MMIO BAR mapped below 4GB by SeaBIOS"
	@rm -f $(OHCI_LOG) $(OHCI_DBG_LOG); \
	qemu-system-x86_64 \
		-machine pc \
		-cdrom $(ISO_LIMINE) \
		-m 1024M \
		-cpu host \
		-enable-kvm \
		-device pci-ohci,id=ohci \
		-drive file=$(DISK_IMG),if=none,format=raw,id=usbdisk0 \
		-device usb-kbd,bus=ohci.0 \
		-device usb-mouse,bus=ohci.0 \
		-device usb-storage,drive=usbdisk0,bus=ohci.0 \
		-boot d \
		-serial stdio \
		-trace "usb_ohci_*" \
		-d guest_errors,unimp \
		-D $(OHCI_DBG_LOG) \
		-no-reboot \
		2>$(OHCI_LOG)
	@echo "[OHCI BIOS] Done. Traces -> $(OHCI_LOG) | QEMU log -> $(OHCI_DBG_LOG)"

AUDIO_BACKEND ?= pa
AUDIO_LOG = qemu_audio.log
AUDIO_DEV = -audiodev $(AUDIO_BACKEND),id=snd0

run-audio-hda: iso-limine
	@echo "[AUDIO] Intel HDA (ICH9) + hda-duplex codec, host backend: $(AUDIO_BACKEND)"
	@echo "[AUDIO] Try: audio, audio-beep 440 1000, audio-play FILE.wav, audio-info"
	qemu-system-x86_64 \
		-machine q35 \
		-cdrom $(ISO_LIMINE) \
		-m 1024M \
		-smp 2 \
		-boot d \
		-serial stdio \
		-vga std \
		$(AUDIO_DEV) \
		-device ich9-intel-hda \
		-device hda-duplex,audiodev=snd0 \
		-d guest_errors,unimp \
		-D $(AUDIO_LOG) \
		-no-reboot

run-audio-ac97: iso-limine
	@echo "[AUDIO] Intel 82801AA AC97 (STAC9700 codec), host backend: $(AUDIO_BACKEND)"
	qemu-system-x86_64 \
		-machine pc \
		-cdrom $(ISO_LIMINE) \
		-m 1024M \
		-smp 2 \
		-boot d \
		-serial stdio \
		-vga std \
		$(AUDIO_DEV) \
		-device AC97,audiodev=snd0 \
		-d guest_errors,unimp \
		-D $(AUDIO_LOG) \
		-no-reboot

run-audio-usb: iso-limine
	@echo "[AUDIO] USB Audio Class 1 device on xHCI, host backend: $(AUDIO_BACKEND)"
	qemu-system-x86_64 \
		-machine q35 \
		-cdrom $(ISO_LIMINE) \
		-m 1024M \
		-smp 2 \
		-boot d \
		-serial stdio \
		-vga std \
		$(AUDIO_DEV) \
		-device qemu-xhci,id=xhci \
		-device usb-kbd,bus=xhci.0 \
		-device usb-audio,audiodev=snd0,bus=xhci.0 \
		-trace "usb_xhci_*" \
		-d guest_errors,unimp \
		-D $(AUDIO_LOG) \
		-no-reboot 2>usb_audio_trace.log

run-audio-all: iso-limine
	@echo "[AUDIO] HDA + AC97 + USB audio together (audio-default N switches the output)"
	qemu-system-x86_64 \
		-machine q35 \
		-cdrom $(ISO_LIMINE) \
		-m 1024M \
		-smp 2 \
		-boot d \
		-serial stdio \
		-vga std \
		$(AUDIO_DEV) \
		-device ich9-intel-hda \
		-device hda-duplex,audiodev=snd0 \
		-device AC97,audiodev=snd0 \
		-device qemu-xhci,id=xhci \
		-device usb-audio,audiodev=snd0,bus=xhci.0 \
		-d guest_errors,unimp \
		-D $(AUDIO_LOG) \
		-no-reboot

run-uhci-log: run-uhci-bios
run-ehci-log: run-ehci-bios
run-ohci-log: run-ohci-bios

ATA_LOG = ata_trace.log
ATA_QEMU_LOG = qemu_debug_ata.log

run-ata-log: iso-limine $(DISK_IMG)
	@echo "[ATA] Preparing disk image + starting QEMU in PATA mode..."

	@rm -f $(ATA_LOG) $(ATA_QEMU_LOG)

	qemu-system-x86_64 \
		-machine pc \
		-cdrom $(ISO_LIMINE) \
		-m 1024M \
		-smp 1 \
		-serial stdio \
		-nodefaults \
		-vga std \
		-drive file=$(DISK_IMG),if=ide,format=raw \
		-d guest_errors,unimp \
		-D $(ATA_QEMU_LOG) \
		-no-reboot \
		2>$(ATA_LOG)

	@echo "[ATA] Logs saved:"
	@echo "  QEMU : $(ATA_QEMU_LOG)"
	@echo "  STDERR: $(ATA_LOG)"

LIMINE_CONF = scripts/limine.conf
ifneq ($(INITRD),)
LIMINE_INITRD_SED = s|^@INITRD@$$|    MODULE_PATH:boot():/initrd|
else
LIMINE_INITRD_SED = /^@INITRD@$$/d
endif

# Writable USB image: GPT/BIOS + FAT32 ESP + a regular exFAT data partition.
# This target creates a NEW regular file only. It never writes a block device
# or replaces an existing image (which may already hold user files).
DATA_SIZE ?= 1G
USB_IMAGE ?= LuOS_usb.img
.PHONY: usb-image
usb-image: $(KERNEL) $(GPU_FIRMWARE_ZIP) $(LIMINE_CONF) $(INITRD)
	@set -eu; \
	img='$(USB_IMAGE)'; data='$(DATA_SIZE)'; \
	case "$$img" in ''|-*|*/*) echo 'USB_IMAGE must be a local .img filename, not a path or device' >&2; exit 2;; *.img) :;; *) echo 'USB_IMAGE must end in .img' >&2; exit 2;; esac; \
	if test -e "$$img" || test -L "$$img"; then echo "Refusing to overwrite $$img; choose a NEW USB_IMAGE filename." >&2; exit 2; fi; \
	for t in sgdisk mkfs.fat mkfs.exfat mmd mcopy limine fsck.exfat dd numfmt; do \
		command -v "$$t" >/dev/null || { echo "Missing tool: $$t" >&2; exit 1; }; \
	done; \
	bytes=$$(numfmt --from=iec -- "$$data"); \
	if test "$$bytes" -lt 33554432 || test "$$bytes" -gt 1099511627776 || test $$((bytes % 1048576)) -ne 0; then echo 'DATA_SIZE must be a whole number of MiB, from 32M to 1T (e.g. 1G).' >&2; exit 2; fi; \
	data_m=$$((bytes / 1048576)); \
	tmp=$$(mktemp -d ./.luos-usb.XXXXXXXX); \
	trap 'rm -rf -- "$$tmp"' EXIT; trap 'exit 1' HUP INT TERM; \
	out="$$tmp/disk.img"; esp="$$tmp/esp.fat"; vol="$$tmp/data.exfat"; \
	sed -e 's|@CMDLINE@|$(KERNEL_CMDLINE)|g' -e '/^    CMDLINE:$$/d' -e '$(LIMINE_INITRD_SED)' "$(LIMINE_CONF)" > "$$tmp/limine.conf"; \
	set -- "$(KERNEL)" "$(GPU_FIRMWARE_ZIP)" "$(LIMINE_PATH)/BOOTX64.EFI" "$(LIMINE_PATH)/limine-bios.sys" "$$tmp/limine.conf"; \
	if test -n "$(INITRD)"; then set -- "$$@" "$(INITRD)"; fi; \
	payload=0; for f do \
		test -f "$$f" || { echo "Not a regular input file: $$f" >&2; exit 1; }; \
		n=$$(stat -c %s -- "$$f"); test "$$n" -lt 4294967296 || { echo "File too large for FAT32 ESP: $$f" >&2; exit 1; }; \
		payload=$$((payload + n)); \
	done; \
	esp_m=$$(( (payload + 1048575) / 1048576 )); esp_m=$$((esp_m + esp_m / 8 + 64)); \
	data_start_m=$$((2 + esp_m)); end_m=$$((data_start_m + data_m)); \
	truncate -s "$$((end_m + 1))M" "$$out"; \
	sgdisk -o \
		-n 1:2048:4095 -t 1:EF02 -c 1:BIOSBOOT \
		-n 2:4096:$$((data_start_m * 2048 - 1)) -t 2:EF00 -c 2:LUOSBOOT \
		-n 3:$$((data_start_m * 2048)):$$((end_m * 2048 - 1)) -t 3:0700 -c 3:LUOSDATA "$$out" >/dev/null; \
	truncate -s "$${esp_m}M" "$$esp"; mkfs.fat -F 32 -h 4096 -n LUOSBOOT "$$esp" >/dev/null; \
	mmd -i "$$esp" ::/EFI ::/EFI/BOOT ::/lib; \
	mcopy -i "$$esp" "$(LIMINE_PATH)/BOOTX64.EFI" ::/EFI/BOOT/BOOTX64.EFI; \
	mcopy -i "$$esp" "$(LIMINE_PATH)/limine-bios.sys" ::/limine-bios.sys; \
	mcopy -i "$$esp" "$$tmp/limine.conf" ::/limine.conf; \
	mcopy -i "$$esp" "$(KERNEL)" ::/kernel.bin; \
	mcopy -i "$$esp" "$(GPU_FIRMWARE_ZIP)" ::/lib/firmware.zip; \
	if test -n "$(INITRD)"; then mcopy -i "$$esp" "$(INITRD)" ::/initrd; fi; \
	truncate -s "$${data_m}M" "$$vol"; \
	mkfs.exfat -L LUOSDATA "$$vol" >/dev/null; fsck.exfat -n "$$vol" >/dev/null; \
	dd if="$$esp" of="$$out" bs=1M seek=2 conv=sparse,notrunc status=none; \
	dd if="$$vol" of="$$out" bs=1M seek="$$data_start_m" conv=sparse,notrunc status=none; \
	limine bios-install "$$out" 1; \
	sgdisk -v "$$out"; \
	ln -T -- "$$out" "$$img"; \
	echo "Created $$img (p2 FAT32 LUOSBOOT; p3 exFAT LUOSDATA $$data). No physical device was changed."

iso-limine: $(KERNEL) $(GPU_FIRMWARE_ZIP) $(LIMINE_CONF)
	@echo "[ISO] Building Limine ISO..."
	@if [ ! -d "$(LIMINE_PATH)" ]; then \
		echo "[ERR] Limine files not found at $(LIMINE_PATH)!"; \
		exit 1; \
	fi

	@rm -rf $(ISO_DIR_LIMINE)
	@mkdir -p $(ISO_DIR_LIMINE)

	@cp $(KERNEL) $(ISO_DIR_LIMINE)/

	@echo "[ISO] Staging the compressed firmware directory into the ISO at /lib/firmware.zip (not linked into the kernel)..."
	@mkdir -p $(ISO_DIR_LIMINE)/lib
	@cp $(GPU_FIRMWARE_ZIP) $(ISO_DIR_LIMINE)/lib/firmware.zip
	@echo "[ISO] $(shell du -h $(GPU_FIRMWARE_ZIP) | cut -f1) ONE /lib/firmware.zip ($(shell unzip -Z1 $(GPU_FIRMWARE_ZIP) | wc -l) entries, $(shell du -sh $(GPU_FIRMWARE_ROOT)/lib/firmware | cut -f1) loose), read on the fly at boot, never unpacked"

	@if [ -n "$(INITRD)" ]; then \
		cp "$(INITRD)" $(ISO_DIR_LIMINE)/initrd; \
		echo "[ISO] Added initrd module: $(INITRD)"; \
	fi
	@sed -e 's|@CMDLINE@|$(KERNEL_CMDLINE)|g' -e '/^    CMDLINE:$$/d' -e '$(LIMINE_INITRD_SED)' $(LIMINE_CONF) > $(ISO_DIR_LIMINE)/limine.conf

	@cp $(LIMINE_PATH)/limine-bios.sys $(ISO_DIR_LIMINE)/
	@cp $(LIMINE_PATH)/limine-bios-cd.bin $(ISO_DIR_LIMINE)/
	@cp $(LIMINE_PATH)/limine-uefi-cd.bin $(ISO_DIR_LIMINE)/

	@xorriso -as mkisofs -quiet \
		-V ISOIMAGE \
		-iso-level 3 \
		-rock \
		-b limine-bios-cd.bin \
		-no-emul-boot -boot-load-size 4 -boot-info-table \
		--efi-boot limine-uefi-cd.bin \
		-efi-boot-part --efi-boot-image --protective-msdos-label \
		$(ISO_DIR_LIMINE) -o $(ISO_LIMINE)

	@echo "[ISO] Installing BIOS bootloader..."
	@limine bios-install $(ISO_LIMINE)

	@echo "ISO created successfully: $(ISO_LIMINE)"

USB_DISK_LOG = usb_flash_trace.log
USB_DISK_QEMU_LOG = qemu_debug_usb_flash.log

fullsource:
	@echo "[EXPORT] Gathering all source files into fullsource.txt..."
	@rm -f fullsource.txt
	@find . include -type f \( -name "*.c" -o -name "*.h" -o -name "*.asm" \) | sort | while read file; do \
		echo "========================================" >> fullsource.txt; \
		echo " FILE: $$file" >> fullsource.txt; \
		echo "========================================" >> fullsource.txt; \
		cat "$$file" >> fullsource.txt; \
		echo -e "\n\n" >> fullsource.txt; \
	done
	@echo "Done!"

unpack:
	@echo "[UNPACK] Extracting files from fullsource.txt..."
	@python3 unpack.py

run-ahci-log: iso-limine $(DISK_IMG)
	@echo "[AHCI] Preparing disk image + starting QEMU..."

	@rm -f $(AHCI_LOG) $(AHCI_QEMU_LOG)

	qemu-system-x86_64 \
		-machine q35 \
		-bios $(OVMF_PATH) \
		-cdrom $(ISO_LIMINE) \
		-m 1024M \
		-smp 1 \
		-serial stdio \
		-nodefaults \
		-vga std \
		-drive file=$(DISK_IMG),if=none,format=raw,id=disk0 \
		-device ich9-ahci,id=ahci \
		-device ide-hd,drive=disk0,bus=ahci.0 \
		-d guest_errors,unimp \
		-D $(AHCI_QEMU_LOG) \
		-no-reboot \
		2>$(AHCI_LOG)

	@echo "[AHCI] Logs saved:"
	@echo "  QEMU : $(AHCI_QEMU_LOG)"
	@echo "  STDERR: $(AHCI_LOG)"

NVME_LOG = nvme_trace.log
NVME_QEMU_LOG = qemu_debug_nvme.log

QEMU_HAS_NVME := $(shell qemu-system-x86_64 -device help 2>/dev/null | grep -q '"nvme"' && echo yes)

run-nvme-log: iso-limine
ifneq ($(QEMU_HAS_NVME),yes)
	@echo "[NVME] This build of QEMU ($(shell command -v qemu-system-x86_64)) does not support -device nvme."
	@echo "[NVME] Skipping NVMe test. Install a QEMU build with NVMe emulation to run this target."
else
	@echo "[NVME] QEMU supports NVMe, preparing disk image + starting QEMU..."

	@rm -f $(NVME_LOG) $(NVME_QEMU_LOG)

	@$(MAKE) --no-print-directory $(NVME_DISK_IMG)

	qemu-system-x86_64 \
		-machine q35 \
		-bios $(OVMF_PATH) \
		-cdrom $(ISO_LIMINE) \
		-m 1024M \
		-smp 1 \
		-serial stdio \
		-nodefaults \
		-vga std \
		-drive file=$(NVME_DISK_IMG),if=none,format=raw,id=nvmedisk0 \
		-device nvme,serial=deadbeef,drive=nvmedisk0 \
		-d guest_errors,unimp \
		-D $(NVME_QEMU_LOG) \
		-no-reboot \
		2>$(NVME_LOG)

	@echo "[NVME] Logs saved:"
	@echo "  QEMU : $(NVME_QEMU_LOG)"
	@echo "  STDERR: $(NVME_LOG)"
endif

SMP_STRESS_CORES ?= 4
STRESS_LOG     = qemu_stress_trace.log
STRESS_DBG_LOG = qemu_stress_debug.log

ifeq ($(QEMU_HAS_NVME),yes)
STRESS_NVME_ARGS = -drive file=$(NVME_DISK_IMG),if=none,format=raw,id=nvmedisk0 \
        -device nvme,serial=deadbeef,drive=nvmedisk0
else
STRESS_NVME_ARGS =
endif

run-stress-log: iso-limine $(DISK_IMG) $(STRESS_DISKS)
	@echo "[STRESS UEFI] SMP ($(SMP_STRESS_CORES) cores) + AHCI + ATA + xHCI/EHCI/UHCI/OHCI"
	@echo "[STRESS UEFI] Input spread across controllers, not duplicated on each:"
	@echo "[STRESS UEFI]   xHCI  -> usb-mouse + usb-storage"
	@echo "[STRESS UEFI]   EHCI  -> usb-kbd   + usb-storage"
	@echo "[STRESS UEFI]   UHCI  -> usb-storage (no input)"
	@echo "[STRESS UEFI]   OHCI  -> usb-storage (no input)"
	@echo "[STRESS UEFI] So there's exactly one working keyboard and one mouse — you can control the kernel,"
	@echo "[STRESS UEFI] but each controller is still really loaded with its own hardware, not just 'listed' in the command line."
	@echo "[STRESS UEFI] Each controller gets its own dedicated 32 MB FAT32 disk image (no shared-file locking issues)."
	@echo "[STRESS UEFI] The main ATA disk remains the big multi-partition disk.img."
ifneq ($(QEMU_HAS_NVME),yes)
	@echo "[STRESS UEFI] This QEMU build doesn't support -device nvme — NVMe skipped, rest of hardware unchanged."
endif
	@rm -f $(STRESS_LOG) $(STRESS_DBG_LOG)
	@$(MAKE) --no-print-directory $(NVME_DISK_IMG)
	qemu-system-x86_64 \
		-machine q35 \
		-bios $(OVMF_PATH) \
		-cdrom $(ISO_LIMINE) \
		-m 1024M \
		-cpu host \
		-enable-kvm \
		-smp $(SMP_STRESS_CORES) \
		-boot d \
		-serial stdio \
		-nodefaults \
		-vga std \
		-no-reboot \
		-no-shutdown \
		-drive file=$(DISK_IMG),if=ide,format=raw \
		-device ich9-ahci,id=ahci0 \
		-drive file=$(DISK_AHCI),if=none,format=raw,id=ahcidisk0 \
		-device ide-hd,drive=ahcidisk0,bus=ahci0.0 \
		$(STRESS_NVME_ARGS) \
		-device qemu-xhci,id=xhci0 \
		-drive file=$(DISK_XHCI),if=none,format=raw,id=xhcidisk0 \
		-device usb-mouse,bus=xhci0.0 \
		-device usb-storage,drive=xhcidisk0,bus=xhci0.0 \
		-device usb-ehci,id=ehci0 \
		-drive file=$(DISK_EHCI),if=none,format=raw,id=ehcidisk0 \
		-device usb-kbd,bus=ehci0.0 \
		-device usb-storage,drive=ehcidisk0,bus=ehci0.0 \
		-device piix4-usb-uhci,id=uhci2 \
		-drive file=$(DISK_UHCI),if=none,format=raw,id=uhcidisk0 \
		-device usb-storage,drive=uhcidisk0,bus=uhci2.0 \
		-device pci-ohci,id=ohci0 \
		-drive file=$(DISK_OHCI),if=none,format=raw,id=ohcidisk0 \
		-device usb-storage,drive=ohcidisk0,bus=ohci0.0 \
		-netdev user,id=net0 \
		-device e1000,netdev=net0 \
		-trace "usb_*" \
		-d guest_errors,unimp,int,cpu_reset \
		-D $(STRESS_DBG_LOG) \
		2>$(STRESS_LOG)
	@echo "[STRESS UEFI] Done. Traces -> $(STRESS_LOG) | QEMU log (incl. int/cpu_reset) -> $(STRESS_DBG_LOG)"

help:
	@echo "LuOS build system"
	@echo ""
	@echo "Build:"
	@echo "  all                  build the kernel ($(KERNEL)) only"
	@echo "  iso-limine           build the kernel, the GPU firmware zip and the bootable Limine ISO ($(ISO_LIMINE))"
	@echo "  usb-image            create a NEW BIOS/UEFI USB .img; FAT32 boot + exFAT LUOSDATA (DATA_SIZE=1G, USB_IMAGE=LuOS_usb.img)"
	@echo "  initfs               build the built-in filesystem image (profile INITFS_PROFILE, firmware INITFS_FIRMWARE)"
	@echo "  initfs-clean         delete the userspace sysroot build cache (packages, initfs, firmware tree)"
	@echo "  gpu-firmware         build $(GPU_FIRMWARE_ZIP) (amdgpu, i915, nvidia + AMD VBIOS files from VBIOS_DIR)"
	@echo "  gpu-firmware-zip     same as gpu-firmware"
	@echo "  vbios-dump           save this machine's AMD VBIOS into VBIOS_DIR (needs sudo)"
	@echo "  vbios-list           list the VBIOS images in VBIOS_DIR"
	@echo "  clean                remove every build output, image, cache and log"
	@echo ""
	@echo "Run in QEMU (each target builds the ISO first):"
	@echo "  run-uefi             UEFI (OVMF), graphics, QEMU monitor, PS/2 input"
	@echo "  run-uefi-smp         UEFI with 4 cores under TCG, GDB stub for SMP debugging"
	@echo "  run-bios             BIOS (SeaBIOS), single core, PS/2 input"
	@echo "  run-bios-2ghz        BIOS, single core, TCG"
	@echo "  run-xhci-uefi        UEFI + xHCI with USB keyboard, mouse and storage"
	@echo "  run-xhci-bios        BIOS + xHCI with USB keyboard, mouse and storage"
	@echo "  run-ehci-bios        BIOS + EHCI with USB keyboard, mouse and storage"
	@echo "  run-uhci-bios        BIOS + UHCI with USB keyboard, mouse and storage"
	@echo "  run-ohci-bios        BIOS + OHCI with USB keyboard, mouse and storage"
	@echo "  run-xhci-log         run-xhci-bios with trace logs"
	@echo "  run-ehci-log         run-ehci-bios with trace logs"
	@echo "  run-uhci-log         run-uhci-bios with trace logs"
	@echo "  run-ohci-log         run-ohci-bios with trace logs"
	@echo "  run-ahci-log         AHCI (SATA) disk with trace logs"
	@echo "  run-ata-log          PATA disk with trace logs"
	@echo "  run-nvme-log         NVMe disk with trace logs (needs QEMU with NVMe emulation)"
	@echo "  run-audio-hda        Intel HDA (ICH9) + hda-duplex codec"
	@echo "  run-audio-ac97       Intel 82801AA AC97 (STAC9700 codec)"
	@echo "  run-audio-usb        USB Audio Class 1 device on xHCI"
	@echo "  run-audio-all        HDA + AC97 + USB audio together"
	@echo "  run-stress-log       SMP stress test: AHCI + ATA + all USB controllers at once"
	@echo ""
	@echo "Source export:"
	@echo "  fullsource           gather every .c/.h/.asm file into fullsource.txt"
	@echo "  unpack               extract the files back from fullsource.txt"
	@echo ""
	@echo "Variables (make VAR=value TARGET):"
	@echo "  KERNEL_CMDLINE       kernel command line of the default boot entry (e.g. gpu.autoinit=1)"
	@echo "  INITFS_PROFILE       built-in filesystem profile (default: $(INITFS_PROFILE))"
	@echo "  INITFS_FIRMWARE      firmware groups packed into the built-in filesystem (default: $(INITFS_FIRMWARE))"
	@echo "  INITRD               extra initrd module for the boot entry"
	@echo "  VBIOS_DIR            directory with VBIOS images (default: $(VBIOS_DIR))"
	@echo "  LIMINE_PATH          Limine installation (default: $(LIMINE_PATH))"
	@echo "  OVMF_PATH            OVMF firmware for the UEFI targets (default: $(OVMF_PATH))"
	@echo "  AUDIO_BACKEND        QEMU host audio backend for run-audio-* (default: $(AUDIO_BACKEND))"
	@echo "  SMP_STRESS_CORES     cores for run-stress-log (default: $(SMP_STRESS_CORES))"

clean:
	@echo "[CLEAN] build outputs, binaries, images and logs..."
	@rm -rf $(BUILD_DIR) $(KERNEL) $(ISO_LIMINE) $(ISO_DIR_LIMINE) LuOS_gpu_firmware.zip
	@rm -rf userspace/sysroot/build userspace/drm/gen userspace/drm/bin userspace/tests/bin userspace/tests/lib
	@$(MAKE) -C $(SCRIPT_DIR) clean >/dev/null 2>&1 || true
	@rm -f $(SCRIPT_RUNTIME) $(RMI_SERVANT)
	@rm -f qemu_cpu_debug.log serial.log fullsource.txt qemu_debug.log \
		$(XHCI_UEFI_LOG) $(XHCI_UEFI_DBG) $(XHCI_BIOS_LOG) $(XHCI_BIOS_DBG) \
		$(UHCI_LOG) $(UHCI_DBG_LOG) $(EHCI_LOG) $(EHCI_DBG_LOG) \
		$(OHCI_LOG) $(OHCI_DBG_LOG) $(DISK_IMG) $(NVME_DISK_IMG) $(STRESS_DISKS) \
		$(AHCI_LOG) $(AHCI_QEMU_LOG) $(ATA_LOG) $(ATA_QEMU_LOG) \
		$(NVME_LOG) $(NVME_QEMU_LOG) $(USB_DISK_LOG) $(USB_DISK_QEMU_LOG) \
		$(STRESS_LOG) $(STRESS_DBG_LOG) $(SMP_LOG) $(SMP_DBG_LOG) $(AUDIO_LOG) \
		usb_audio_trace.log
	@echo "Cleanup complete - the tree is source-only again."
