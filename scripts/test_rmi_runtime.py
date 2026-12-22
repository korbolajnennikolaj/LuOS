#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj
"""Build and boot the RMI runtime contracts without GPU firmware or a Linux guest."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import time

ROOT = Path(__file__).resolve().parent.parent
TESTS = (
    ('exec /thread_contract', 'thread_contract: PASS'),
    ('exec /process_contract', 'process_contract: PASS'),
    ('exec /cpp_thread_contract', 'CPP THREAD CONTRACT PASS'),
    ('exec /std_thread_contract', 'REAL STD THREAD CONTRACT PASS'),
    ('exec /rust_thread_contract', 'RUST PROCESS CONTRACT PASS'),
    ('lua-file /process_contract.lua', 'lua process contract: PASS'),
    ('python-file /process_contract.py', 'python process contract: PASS'),
    ('python-file /multiprocessing_contract.py', 'MICROPYTHON CANCELLATION PASS'),
)


def run(*args, **kwargs):
    subprocess.run(args, cwd=ROOT, check=True, **kwargs)


def build(out, limine_path, limine):
    rootfs = out / 'rootfs'
    boot = out / 'boot'
    rootfs.mkdir(exist_ok=True)
    boot.mkdir(exist_ok=True)
    run('make', '-C', 'userspace/rmi/libc')
    run('make', '-C', 'userspace/rmi/examples', 'thread_contract', 'cpp_thread_contract')
    run('sh', 'userspace/rmi/examples/process_contract.sh')
    run('make', '-C', 'userspace/rmi/rust/thread_contract')
    run('make', '-C', 'userspace/rmi/cxx')
    shutil.copy2(ROOT / 'userspace/rmi/cxx/std_thread_contract', rootfs / 'std_thread_contract')
    examples = ROOT / 'userspace/rmi/examples'
    for name in ('thread_contract', 'process_contract', 'cpp_thread_contract',
                 'process_contract.lua', 'process_contract.py', 'runtime_module.lua'):
        shutil.copy2(examples / name, rootfs / name)
    shutil.copy2(ROOT / 'userspace/rmi/rust/thread_contract/thread_contract',
                 rootfs / 'rust_thread_contract')
    for name in ('mp_worker.py', 'multiprocessing_contract.py'):
        shutil.copy2(ROOT / 'userspace/script/tests' / name, rootfs / name)
    initfs = out / 'initfs.img'
    run('python3', 'userspace/sysroot/mkinitfs.py', str(initfs), '--profile', 'rmi',
        '--firmware', 'none', '--extra', str(rootfs))
    kernel = out / 'kernel.bin'
    run('make', 'all', f'BUILD_DIR={out / "objects"}', f'KERNEL={kernel}', f'INITFS={initfs}')
    shutil.copy2(kernel, boot / 'kernel.bin')
    for name in ('limine-bios.sys', 'limine-bios-cd.bin'):
        shutil.copy2(limine_path / name, boot / name)
    (boot / 'limine.conf').write_text('timeout: 0\n/LuOS\n    protocol: limine\n'
                                    '    path: boot():/kernel.bin\n    cmdline: nomodeset\n')
    iso = out / 'test.iso'
    run('xorriso', '-as', 'mkisofs', '-b', 'limine-bios-cd.bin', '-no-emul-boot',
        '-boot-load-size', '4', '-boot-info-table', str(boot), '-o', str(iso))
    run(limine, 'bios-install', str(iso))


def guest(out, qemu, bios_dir, timeout):
    serial = out / 'serial.log'
    serial.write_text('')
    cmd = [qemu, '-machine', 'pc,accel=tcg', '-cpu', 'qemu64,+x2apic', '-m', '512',
           '-smp', '4', '-vga', 'std', '-nic', 'none', '-cdrom', str(out / 'test.iso'),
           '-display', 'none', '-serial', f'file:{serial}', '-monitor', 'stdio',
           '-no-reboot', '-no-shutdown']
    if bios_dir:
        cmd += ['-L', str(bios_dir)]
    with (out / 'monitor.log').open('wb') as monitor:
        vm = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=monitor, stderr=monitor)

        def wait_for(marker, start=0):
            end = time.monotonic() + timeout
            while time.monotonic() < end:
                if vm.poll() is not None:
                    raise RuntimeError(f'QEMU exited with {vm.returncode}')
                text = serial.read_text(errors='replace')
                index = text.find(marker, start)
                if index >= 0:
                    return text, index + len(marker)
                time.sleep(0.2)
            raise TimeoutError(f'No {marker!r}; see {serial}')

        def send(command):
            keys = {' ': 'spc', '/': 'slash', '_': 'shift-minus', '.': 'dot',
                    '-': 'minus', '\n': 'ret'}
            for char in command + '\n':
                vm.stdin.write(f'sendkey {keys.get(char, char)} 50\n'.encode())
                vm.stdin.flush()
                time.sleep(0.13)

        try:
            text, offset = wait_for('luos # ')
            time.sleep(2)
            if 'Scheduler started on 4 core(s)' not in text:
                raise RuntimeError('Expected four guest cores')
            failures = []
            for command, marker in TESTS:
                print(f'RUN {command}', flush=True)
                send(command)
                text, end = wait_for('luos # ', offset)
                segment = text[offset:end]
                print(segment, flush=True)
                if marker not in segment:
                    failures.append(command)
                offset = end
            if failures:
                raise RuntimeError('Failed guest contracts: ' + ', '.join(failures))
            print('RMI runtime: all guest contracts passed', flush=True)
        finally:
            if vm.poll() is None:
                try:
                    vm.stdin.write(b'quit\n')
                    vm.stdin.flush()
                    vm.wait(timeout=10)
                except (BrokenPipeError, subprocess.TimeoutExpired):
                    vm.kill()
                    vm.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, default=ROOT / 'build/rmi-runtime-guest')
    parser.add_argument('--limine-path', type=Path,
                        default=Path(os.environ.get('LIMINE_PATH', '/usr/share/limine')))
    parser.add_argument('--limine', default='limine')
    parser.add_argument('--qemu', default='qemu-system-x86_64')
    parser.add_argument('--bios-dir', type=Path)
    parser.add_argument('--timeout', type=float, default=120)
    parser.add_argument('--skip-build', action='store_true', help='boot an existing test.iso')
    args = parser.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    if not args.skip_build:
        build(out, args.limine_path, args.limine)
    guest(out, args.qemu, args.bios_dir, args.timeout)


if __name__ == '__main__':
    main()
