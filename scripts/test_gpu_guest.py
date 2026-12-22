#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build and test native RMI GL/EGL/Vulkan clients in a software Mesa LuOS guest."""
import argparse
from collections import Counter
from pathlib import Path
import os
import re
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parent.parent
# name, shell command, success marker, expected framebuffer center and palette
CASES = (
    ('gl-core', 'exec /gl_standard_test', 'GL_STANDARD PASS', None, ()),
    ('gl-compat', 'exec /gl_standard_test compat', 'GL_STANDARD PASS', None, ()),
    ('egl', 'exec /egl_standard_test', 'EGL STANDARD PASS', None, ()),
    ('vk-indexed', 'exec /vk_surface_draw_indexed --software',
     'Vulkan draw: 2/2 indexed flips; error 0, close 0', (0, 255, 255),
     ((16, 32, 64), (0, 255, 0), (0, 255, 255), (255, 255, 0), (255, 0, 255))),
    ('vk-spirv', 'exec /vk_surface_draw_indexed --software-spirv',
     'SPIRV_VALIDATED_MATERIAL PASS', (255, 0, 255),
     ((16, 32, 64), (0, 0, 255), (255, 0, 255), (0, 255, 255), (255, 255, 0))),
    ('vk-query', 'exec /vk_physical_query_test', 'VK QUERY PASS', None, ()),
    ('vk-resources', 'exec /vk_device_resources_test',
     'Vulkan resource zero init, requirements, non-overlap, 32771-byte staged write/read, stale and typed-token refusal: PASS', None, ()),
    ('vk-transfer', 'exec /vk_transfer_contract', 'refs/stale/overlap/range PASS', None, ()),
    ('vk-descriptors', 'exec /vk_descriptor_test', 'VK DESCRIPTOR PASS real UBO sets/layout/pool ownership and replacement', None, ()),
    ('vk-variants', 'exec /vk_surface_draw_indexed_variants', 'VK_PIPELINE_VARIANTS PASS',
     ((1, 4, 1, 2, (255, 0, 255)), (3, 4, 1, 2, (255, 0, 0))),
     ((0, 0, 0), (255, 0, 255), (255, 0, 0))),
    ('vk-graphics-standard', 'exec /vk_surface_draw_indexed_standard',
     'VK_GRAPHICS_STANDARD PASS', (0, 255, 255), ((0, 0, 0), (0, 255, 255))),
    ('vk-sync', 'exec /vk_sync_test', 'VK SYNC PASS native queue identity, queue/device idle, no advertised device extensions, stale session rejection', None, ()),
    ('vk-uniform', 'exec /vk_uniform_draw_test', 'VK UNIFORM DRAW PASS',
     ((1, 2, 1, 2, ((51, 178, 102), (51, 179, 102))),),
     ((16, 32, 64), ((51, 178, 102), (51, 179, 102)))),
    ('ownership', 'exec /gpu_surface_ownership_test', 'GPU_OWNERSHIP PASS', None, ()),
)
TEST_PROGRAMS = tuple(sorted({case[1].split()[1].lstrip('/') for case in CASES}))


def run(*args):
    subprocess.run(args, cwd=ROOT, check=True)


def build(out, limine_path, limine, cache, jobs):
    rootfs, boot = out / 'rootfs', out / 'boot'
    rootfs.mkdir(exist_ok=True)
    boot.mkdir(exist_ok=True)
    run('make', '-C', 'userspace/rmi/libc')
    run('make', '-C', 'userspace/rmi/examples', *TEST_PROGRAMS)
    for name in TEST_PROGRAMS:
        shutil.copy2(ROOT / 'userspace/rmi/examples' / name, rootfs / name)
    initfs = out / 'initfs.img'
    image_args = ['python3', 'userspace/sysroot/mkinitfs.py', str(initfs),
                  '--profile', 'mesa', '--firmware', 'none', '--extra', str(rootfs)]
    if cache:
        image_args.extend(('--cache', str(cache)))
    run(*image_args)
    kernel = out / 'kernel.bin'
    run('make', f'-j{jobs}', 'all', f'BUILD_DIR={out / "objects"}',
        f'KERNEL={kernel}', f'INITFS={initfs}')
    shutil.copy2(kernel, boot / 'kernel.bin')
    for name in ('limine-bios.sys', 'limine-bios-cd.bin'):
        shutil.copy2(limine_path / name, boot / name)
    (boot / 'limine.conf').write_text('timeout: 0\n/LuOS\n    protocol: limine\n'
                                     '    path: boot():/kernel.bin\n    cmdline: nomodeset\n')
    iso = out / 'test.iso'
    run('xorriso', '-as', 'mkisofs', '-b', 'limine-bios-cd.bin', '-no-emul-boot',
        '-boot-load-size', '4', '-boot-info-table', str(boot), '-o', str(iso))
    run(limine, 'bios-install', str(iso))
    return iso


def check_pixels(captures, center, colors):
    for file in captures:
        try:
            with file.open('rb') as p:
                if p.readline().strip() != b'P6':
                    continue
                size = p.readline()
                while size.startswith(b'#'):
                    size = p.readline()
                width, height = map(int, size.split())
                if p.readline().strip() != b'255':
                    continue
                pixels = p.read()
        except (OSError, ValueError):
            continue
        if width <= 0 or height <= 0 or len(pixels) != width * height * 3:
            continue
        points = ((1, 2, 1, 2, center),) if isinstance(center[0], int) else center
        samples = []
        for xn, xd, yn, yd, expected in points:
            x, y = width * xn // xd, height * yn // yd
            offset = (y * width + x) * 3
            samples.append((x, y, tuple(pixels[offset:offset+3]), expected))
        def alternatives(expected):
            return (expected,) if isinstance(expected[0], int) else expected
        if not all(actual in alternatives(expected) for _, _, actual, expected in samples):
            continue
        counts = Counter(zip(pixels[0::3], pixels[1::3], pixels[2::3]))
        totals = [(color, sum(counts[c] for c in alternatives(color))) for color in colors]
        if all(n >= width * height // 100 for _, n in totals):
            print(f'PASS pixels {file.name} {width}x{height} samples={samples} '
                  f'palette={totals}', flush=True)
            return True
    return False


def guest(out, iso, qemu, bios_dir, timeout, cases):
    # Use a fresh directory, so an earlier prompt or framebuffer can never pass.
    log = Path(tempfile.mkdtemp(prefix='guest-', dir=out))
    serial = log / 'serial.log'
    serial.write_text('')
    if '/' in qemu:
        qemu = str(Path(qemu).resolve())
    cmd = [qemu, '-machine', 'pc,accel=tcg', '-cpu', 'max', '-m', '3072',
           '-smp', '4', '-vga', 'std', '-nic', 'none', '-cdrom', str(iso.resolve()),
           '-display', 'none', '-serial', f'file:{serial}', '-monitor', 'stdio',
           '-no-reboot', '-no-shutdown']
    if bios_dir:
        cmd += ['-L', str(bios_dir)]
    print(f'Guest evidence: {log}', flush=True)
    with (log / 'monitor.log').open('wb') as monitor:
        vm = subprocess.Popen(cmd, cwd=log, stdin=subprocess.PIPE, stdout=monitor, stderr=monitor)

        def mon(command):
            vm.stdin.write((command+'\n').encode())
            vm.stdin.flush()

        def wait_for(marker, start=0, capture_name=None):
            end = time.monotonic() + timeout
            captures = []
            last_capture = 0.0
            while time.monotonic() < end:
                if vm.poll() is not None:
                    raise RuntimeError(f'QEMU exited with {vm.returncode}; see {serial}')
                text = serial.read_text(errors='replace')
                index = text.find(marker, start)
                if index >= 0:
                    return text, index+len(marker), captures
                if capture_name and time.monotonic()-last_capture >= 0.3:
                    name = f'{capture_name}-{len(captures):03}.ppm'
                    mon(f'screendump {name}')
                    captures.append(log / name)
                    last_capture = time.monotonic()
                time.sleep(0.15)
            raise TimeoutError(f'No {marker!r}; see {serial}')

        def send(command):
            keys = {' ': 'spc', '/': 'slash', '_': 'shift-minus', '.': 'dot',
                    '-': 'minus', '\n': 'ret'}
            for char in command + '\n':
                mon(f'sendkey {keys.get(char, char)} 50')
                time.sleep(0.22)

        try:
            text, _, _ = wait_for('luos # ')
            online = {int(core) for core in re.findall(r'\[scheduler_start\] core (\d+) run queue online', text)}
            if 'all 4 CPUs online' not in text or not {0, 1, 2, 3} <= online:
                raise RuntimeError('Expected four online guest scheduler queues')
            text, _, _ = wait_for('renderer: llvmpipe')
            # Mesa bootstrap can finish after the initial shell prompt.
            if 'renderer: llvmpipe' not in text:
                raise RuntimeError('Expected llvmpipe software rendering')
            time.sleep(2)
            offset = len(serial.read_text(errors='replace'))
            failures = []
            for name, command, marker, center, colors in cases:
                print(f'RUN {command}', flush=True)
                send(command)
                text, end, captures = wait_for('luos # ', offset, name if center else None)
                segment = text[offset:end]
                print(segment, flush=True)
                program = re.escape(Path(command.split()[1]).name[:31])
                parent = re.search(r'\[user_main\] pid (\d+) \(' + program + r'\)', segment)
                exited = False
                if parent:
                    pid = parent.group(1)
                    exited = bool(re.search(r'\[proc_teardown\] pid ' + pid + r' \(' + program + r'\) exited with 0(?:\D|$)', segment))
                good = marker in segment and exited
                if center and good:
                    good = check_pixels(captures, center, colors)
                if not good:
                    failures.append(name)
                print(('PASS ' if good else 'FAIL ') + name, flush=True)
                offset = end
            if failures:
                raise RuntimeError('Failed guest contracts: ' + ', '.join(failures))
            print('GPU guest contracts passed', flush=True)
        finally:
            if vm.poll() is None:
                try:
                    mon('quit')
                    vm.wait(timeout=10)
                except (BrokenPipeError, subprocess.TimeoutExpired):
                    vm.kill()
                    vm.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, default=ROOT / 'build/gpu-guest')
    parser.add_argument('--limine-path', type=Path,
                        default=Path(os.environ.get('LIMINE_PATH', '/usr/share/limine')))
    parser.add_argument('--limine', default='limine')
    parser.add_argument('--qemu', default='qemu-system-x86_64')
    parser.add_argument('--bios-dir', type=Path)
    parser.add_argument('--cache', type=Path)
    parser.add_argument('--jobs', type=int, default=max(1, min(8, os.cpu_count() or 1)))
    parser.add_argument('--timeout', type=float, default=120)
    parser.add_argument('--skip-build', action='store_true', help='boot an existing test.iso')
    parser.add_argument('--iso', type=Path, help='boot this prepared Mesa test ISO instead of building')
    parser.add_argument('--case', action='append', choices=[case[0] for case in CASES],
                        help='run only the named contract; may be repeated')
    args = parser.parse_args()
    if args.jobs <= 0 or args.timeout <= 0:
        parser.error('jobs and timeout must be positive')
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    iso = args.iso.resolve() if args.iso else out / 'test.iso'
    if not args.iso and not args.skip_build:
        iso = build(out, args.limine_path.resolve(), args.limine,
                    args.cache.resolve() if args.cache else None, args.jobs)
    if not iso.is_file():
        parser.error(f'ISO not found: {iso}')
    cases = [case for case in CASES if not args.case or case[0] in args.case]
    guest(out, iso, args.qemu, args.bios_dir.resolve() if args.bios_dir else None, args.timeout, cases)


if __name__ == '__main__':
    main()
