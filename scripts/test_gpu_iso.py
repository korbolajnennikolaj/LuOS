#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Boot the actual LuOS make iso-limine output and regress software rendering.

During the cold demo checks, do not initialize the GPU. Use the standard VGA
emulator as a firmware/simpledrm framebuffer; Mesa must report llvmpipe. Each demo
must finish with nonzero frames, show cube-specific pixels on the *visible* VGA
framebuffer, and return to a visible console. Running GL/Vulkan twice with
optional native RMI contracts interleaved checks cleanup/reuse as well.
--kms-route runs a separate final post-init emulated KMS route check.
"""
import argparse
import collections
import json
import os
from pathlib import Path
import re
import shutil
import select
import subprocess
import tempfile
import time

PROMPT = 'luos # '
RMI_CASES = (
    ('exec /gl_standard_test', 'GL_STANDARD PASS'),
    ('exec /vk_surface_draw_indexed --software',
     'Vulkan draw: 2/2 indexed flips; error 0, close 0'),
    ('exec /gpu_surface_ownership_test', 'GPU_OWNERSHIP PASS'),
)


def read_ppm(file):
    # QEMU screendump emits binary P6 with width, height, maxval lines.
    with file.open('rb') as f:
        if f.readline().strip() != b'P6':
            raise ValueError(f'not P6: {file}')
        size = f.readline()
        while size.startswith(b'#'):
            size = f.readline()
        width, height = map(int, size.split())
        if f.readline().strip() != b'255':
            raise ValueError(f'not 8-bit RGB: {file}')
        pixels = f.read()
    if width <= 0 or height <= 0 or len(pixels) != width * height * 3:
        raise ValueError(f'incomplete screendump: {file}')
    return width, height, pixels


def cube_pixels(file):
    width, height, p = read_ppm(file)
    # gpu_demo_gl.c and gpu_demo_vk.c clear to (0.05, 0.05, 0.08).
    # gpu_demo_math.h assigns every cube face a distinct RGB combination
    # of 0.2 and 1.0. These are not the shell's text or background colors.
    near = lambda x, y: abs(x - y) <= 2
    clear = lambda rgb: all(near(x, y) for x, y in zip(rgb, (13, 13, 20)))
    face = lambda rgb: all(near(x, 51) or near(x, 255) for x in rgb) and \
        any(near(x, 51) for x in rgb) and any(near(x, 255) for x in rgb)
    counts = collections.Counter(zip(p[0::24], p[1::24], p[2::24]))
    samples = sum(counts.values())
    background = sum(n for rgb, n in counts.items() if clear(rgb))
    colored = sum(n for rgb, n in counts.items() if face(rgb))
    i = ((height // 2) * width + width // 2) * 3
    center = tuple(p[i:i + 3])
    stats = f'{width}x{height}, clear={background/samples:.1%}, faces={colored/samples:.1%}, center={center}'
    return background >= samples / 4 and colored >= samples / 100 and face(center), stats


def console_pixels(file):
    width, height, p = read_ppm(file)
    # The shell prints a light-cyan prompt on black; confirm the scanout is
    # back to a console, not merely a serial prompt behind the old image.
    cube, _ = cube_pixels(file)
    return (not cube and p.count(b'\x55\xff\xff') >= 8 and
            p.count(b'\0\0\0') >= width * height // 5)


class QMP:
    def __init__(self, vm, timeout):
        # QMP over stdio needs no Unix/TCP sockets, so the test is also
        # supported in restricted build/test containers.
        self.reader = vm.stdout
        self.writer = vm.stdin
        self.timeout = timeout
        self.buffer = b''
        self.read()
        self.cmd('qmp_capabilities')

    def read(self):
        deadline = time.monotonic() + self.timeout
        while b'\n' not in self.buffer:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([self.reader], [], [], remaining)[0]:
                raise TimeoutError('No QMP response')
            chunk = os.read(self.reader.fileno(), 65536)
            if not chunk:
                raise RuntimeError('QMP disconnected')
            self.buffer += chunk
        line, self.buffer = self.buffer.split(b'\n', 1)
        return json.loads(line)

    def cmd(self, name, **args):
        self.writer.write(json.dumps({'execute': name, 'arguments': args}).encode() + b'\n')
        self.writer.flush()
        while True:
            result = self.read()
            if 'error' in result:
                raise RuntimeError(f'{name}: {result["error"]}')
            if 'return' in result:
                return result['return']

    def send(self, command):
        keys = {' ': 'spc', '/': 'slash', '_': 'shift-minus', '.': 'dot', '-': 'minus', '\n': 'ret'}
        for char in command + '\n':
            self.cmd('human-monitor-command', **{'command-line': f'sendkey {keys.get(char, char)} 50'})
            time.sleep(0.16)

    def capture(self, file):
        self.cmd('screendump', filename=str(file))

    def close(self):
        self.writer.close()
        self.reader.close()


def test(args):
    args.out.mkdir(parents=True, exist_ok=True)
    log = Path(tempfile.mkdtemp(prefix='guest-', dir=args.out.resolve()))
    serial = log / 'serial.log'
    serial.touch()
    print(f'Evidence: {log}', flush=True)
    qemu = str(Path(args.qemu).resolve()) if '/' in args.qemu else args.qemu
    with (log / 'qemu.log').open('wb') as vm_log:
        cmd = [qemu, '-machine', 'pc,accel=tcg', '-cpu', 'max', '-m', args.memory,
               '-smp', str(args.smp), '-vga', 'std', '-nic', 'none', '-boot', 'd',
               '-cdrom', str(args.iso.resolve()), '-display', 'none',
               '-serial', f'file:{serial}', '-monitor', 'none',
               '-qmp', 'stdio', '-no-reboot', '-no-shutdown']
        if args.bios_dir:
            cmd += ['-L', str(args.bios_dir.resolve())]
        print('QEMU:', ' '.join(cmd), flush=True)
        vm = subprocess.Popen(cmd, cwd=log, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=vm_log)
        qmp = None
        try:
            qmp = QMP(vm, min(30, args.timeout))
            def wait_prompt(start=0, capture_name=None):
                limit = time.monotonic() + args.timeout
                next_capture = 0
                screenshots = []
                while time.monotonic() < limit:
                    if vm.poll() is not None:
                        raise RuntimeError(f'QEMU exited ({vm.returncode}); see {log}')
                    text = serial.read_text(errors='replace')
                    index = text.find(PROMPT, start)
                    if index >= 0:
                        return text[start:index + len(PROMPT)], index + len(PROMPT), screenshots
                    if start == 0 and not capture_name and time.monotonic() >= next_capture:
                        # Preserve the actual boot display if kernel serial
                        # never appears (e.g. Limine boot/ROM issues).
                        try:
                            qmp.capture(log / 'boot-latest.ppm')
                        except RuntimeError as err:
                            print(f'Boot display not ready: {err}', flush=True)
                        next_capture = time.monotonic() + 8
                    if capture_name and time.monotonic() >= next_capture:
                        scratch = log / f'{capture_name}-latest.ppm'
                        qmp.capture(scratch)
                        good, stats = cube_pixels(scratch)
                        if good and not screenshots:
                            evidence = log / f'{capture_name}-cube.ppm'
                            shutil.copyfile(scratch, evidence)
                            screenshots.append(evidence)
                            print(f'PASS visible {capture_name}: {stats}', flush=True)
                        next_capture = time.monotonic() + .25
                    time.sleep(.1)
                raise TimeoutError(f'No fresh shell prompt; see {log}')

            text, offset, _ = wait_prompt()
            # Mesa bootstrap can finish asynchronously after the shell appears.
            limit = time.monotonic() + args.timeout
            while 'renderer: llvmpipe' not in serial.read_text(errors='replace'):
                if vm.poll() is not None or time.monotonic() >= limit:
                    raise RuntimeError('Mesa never reported llvmpipe; see serial.log')
                time.sleep(.2)
            if args.version and args.version not in serial.read_text(errors='replace'):
                raise RuntimeError(f'Expected version {args.version} in boot log')
            qmp.capture(log / 'boot-console.ppm')
            print('PASS booted default ISO and Mesa llvmpipe', flush=True)
            failures = []
            offset = len(serial.read_text(errors='replace'))

            def run(command, capture=None):
                nonlocal offset
                print(f'RUN {command}', flush=True)
                qmp.send(command)
                segment, offset, images = wait_prompt(offset, capture)
                print(segment, flush=True)
                return segment, images

            # Do not refresh the GPU registry with gpu-devs before the cold
            # first demo: that would hide the device-selection regression.
            for round_ in (1, 2):
                for name in ('kmscube', 'vkkmv'):
                    ident = f'{name}-{round_}'
                    segment, captures = run(f'{name} {args.seconds}', ident)
                    ok = re.search(rf'{name}: OK \(([0-9]+) frames, ([0-9]+) fps\)', segment)
                    # No-init software branch marker is issued by cmd_cube in
                    # shell_hw.c. Failure messages and zero frames cannot pass.
                    good = bool(ok and int(ok[1]) > 0 and captures and
                                f'{name}: no external card' in segment and 'failed:' not in segment)
                    restored = log / f'{ident}-console.ppm'
                    # Prompt serial output can precede framebuffer flushing.
                    deadline = time.monotonic() + 5
                    while True:
                        qmp.capture(restored)
                        if console_pixels(restored):
                            break
                        if time.monotonic() >= deadline:
                            good = False
                            print(f'FAIL visible console restore: {restored}', flush=True)
                            break
                        time.sleep(.2)
                    if not good:
                        failures.append(ident)
                    print(('PASS ' if good else 'FAIL ') + ident, flush=True)
                if round_ == 1:
                    run('gpu-devs')
                if round_ == 1 and args.rmi:
                    for command, marker in RMI_CASES:
                        segment, _ = run(command)
                        name = re.escape(Path(command.split()[1]).name[:31])
                        process = re.search(r'\[user_main\] pid (\d+) \(' + name + r'\)', segment)
                        exited = process and re.search(r'\[proc_teardown\] pid ' + process[1] + r' \(' + name + r'\) exited with 0(?:\D|$)', segment)
                        good = bool(marker in segment and exited)
                        if not good:
                            failures.append(command)
                        print(('PASS ' if good else 'FAIL ') + command, flush=True)
            if args.kms_route:
                # The emulated Bochs KMS adapter has no firmware requirement.
                # This checks device/monitor discovery, not hardware GL/Vulkan.
                seg, _ = run('exec /gpu_route_test software')
                if not re.search(r'GPU_ROUTE PASS software dev=-1 mon=-1 gen=\d+', seg):
                    failures.append('native RMI software-route query')
                seg, _ = run('gpu-init')
                if 'GPU stack started:' not in seg:
                    failures.append('gpu-init (emulated KMS)')
                else:
                    seg, _ = run('exec /gpu_route_test hardware')
                    if not re.search(r'GPU_ROUTE PASS hardware dev=\d+ mon=\d+ gen=\d+', seg):
                        failures.append('native RMI hardware-route query')
                    else:
                        print('PASS native RMI route on emulated KMS (no acceleration claim)', flush=True)
            if failures:
                raise RuntimeError('Regressions: ' + ', '.join(failures))
            print('PASS software GL/Vulkan ISO regression tests', flush=True)
        finally:
            if vm.poll() is None:
                try:
                    if qmp:
                        qmp.cmd('quit')
                    else:
                        vm.terminate()
                    vm.wait(timeout=10)
                except (OSError, RuntimeError, subprocess.TimeoutExpired):
                    vm.kill()
                    vm.wait()
            if qmp:
                qmp.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--iso', type=Path, default=Path('LuOS_limine.iso'))
    parser.add_argument('--out', type=Path, default=Path('build/gpu-iso-test'))
    parser.add_argument('--qemu', default='qemu-system-x86_64')
    parser.add_argument('--bios-dir', type=Path)
    parser.add_argument('--memory', default='3072')
    parser.add_argument('--smp', type=int, default=4)
    parser.add_argument('--seconds', type=int, default=10)
    parser.add_argument('--timeout', type=float, default=180)
    parser.add_argument('--version', help='require this version string in the boot log')
    parser.add_argument('--rmi', action='store_true', help='also run included native RMI contracts (tests initfs profile)')
    parser.add_argument('--kms-route', action='store_true',
                        help='after no-init tests, initialize emulated Bochs KMS and test native route discovery')
    args = parser.parse_args()
    if not args.iso.is_file():
        parser.error(f'ISO not found: {args.iso}; run make iso-limine first')
    if args.seconds < 2 or args.timeout <= 0 or args.smp <= 0:
        parser.error('seconds >= 2, positive timeout and SMP required')
    test(args)


if __name__ == '__main__':
    main()
