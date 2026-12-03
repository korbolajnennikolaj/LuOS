#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

import os
import socket
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
TOOLS = os.environ.get("LUOS_TOOLS", "/home/z/my-project/work/tools")
QEMU = os.environ.get("QEMU", TOOLS + "/sysroot/usr/bin/qemu-system-x86_64")
BIOS = os.environ.get("QEMU_BIOS", TOOLS + "/sysroot/usr/share/qemu")
ISO = os.environ.get("ISO", ROOT + "/LuOS_limine.iso")
OUT = os.environ.get("QEMU_OUT", "/tmp/luos-qemu-test")
SOCK = OUT + ".sock"
SERIAL = OUT + ".serial"

KEYS = {
    " ": "spc", "\n": "ret", "-": "minus", ".": "dot", "/": "slash", "_": "shift-minus",
    "=": "equal", ",": "comma", ";": "semicolon", "'": "apostrophe", '"': "shift-apostrophe",
    "(": "shift-9", ")": "shift-0", "[": "bracketleft", "]": "bracketright",
    "{": "shift-bracketleft", "}": "shift-bracketright", ":": "shift-semicolon",
    "+": "shift-equal", "<": "shift-comma", ">": "shift-dot", "?": "shift-slash",
    "!": "shift-1", "@": "shift-2", "#": "shift-3", "$": "shift-4", "%": "shift-5",
    "^": "shift-6", "&": "shift-7", "*": "shift-8",
}


def key_name(c):
    if c in KEYS:
        return KEYS[c]
    if c.isalpha():
        return c.lower() if c.islower() else "shift-" + c.lower()
    if c.isdigit():
        return c
    raise ValueError("no key for %r" % c)


def main():
    os.makedirs(OUT, exist_ok=True)
    for p in (SOCK, SERIAL, OUT + ".pid"):
        try:
            os.unlink(p)
        except OSError:
            pass
    env = dict(os.environ)
    env["LD_LIBRARY_PATH"] = TOOLS + "/sysroot/usr/lib/x86_64-linux-gnu:" + TOOLS + "/sysroot/usr/lib"
    cmd = [QEMU, "-L", BIOS, "-cdrom", ISO, "-m", "1024", "-boot", "d",
           "-display", "none", "-vnc", ":0", "-serial", "file:" + SERIAL,
           "-monitor", "unix:" + SOCK + ",server,nowait", "-pidfile", OUT + ".pid"]
    p = subprocess.Popen(cmd, env=env, stdout=open(OUT + ".stdout", "wb"), stderr=subprocess.STDOUT)
    for _ in range(100):
        if os.path.exists(SOCK):
            break
        time.sleep(0.1)
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(SOCK)
    s.settimeout(2)
    time.sleep(0.5)
    try:
        s.recv(8192)
    except Exception:
        pass

    def hmp(text):
        s.sendall((text + "\n").encode())
        time.sleep(0.05)

    def type_line(text):
        for c in text:
            hmp("sendkey " + key_name(c))
            time.sleep(0.02)
        hmp("sendkey ret")
        time.sleep(0.2)

    def shot(name):
        hmp("screendump " + OUT + "/" + name + ".ppm")
        time.sleep(0.4)

    time.sleep(12)
    shot("boot")
    time.sleep(3)
    for name, line, wait in [
        ("list", "rmi list", 2),
        ("selftest", "rmi selftest", 10),
        ("lua", "lua-run print(rmi.version())", 2),
        ("python", "python-run import rmi;print(rmi.version())", 2),
        ("python_get", "python-run import rmi;k=rmi.import_space(rmi.NAMED,'kernel');print(rmi.get(k,'version'))", 3),
        ("time", "rmi get time uptime_ms", 1),
        ("gpu_info", "rmi call gpu api_info", 2),
        ("gpu_devs", "rmi call gpu devices", 1),
        ("gpu_count", "rmi get gpu device_count", 1),
        ("mounts", "rmi call fs mounts", 1),
        ("usb", "rmi call usb devices", 1),
        ("audio", "rmi call audio devices", 1),
        ("keyboard", "rmi call keyboard state", 1),
        ("mouse", "rmi call mouse state", 1),
        ("process", "rmi call process list", 1),
        ("scheduler", "rmi call scheduler snapshot", 1),
        ("service", "rmi call service list", 1),
        ("pci", "rmi call pci devices", 1),
        ("storage", "rmi call storage devices", 1),
        ("display", "rmi call display info", 1),
        ("console", "rmi call console resolution", 1),
        ("logger", "rmi get logger buffer_used", 1),
        ("power", "rmi get power can_shutdown", 1),
        ("gpu_open", "rmi call gpu client_open 0 1", 3),
        ("gl_error", "rmi call gpu call_gl_int 0 glGetError", 3),
        ("gl_sig", "rmi call gpu gl_sig glClearColor", 1),
        ("vk_sig", "rmi call gpu vk_sig vkCreateInstance", 1),
        ("gpu_close", "rmi call gpu client_close 0", 1),
    ]:
        type_line("clear")
        time.sleep(0.5)
        type_line(line)
        time.sleep(wait)
        shot(name)
    s.close()
    p.terminate()
    try:
        p.wait(timeout=5)
    except subprocess.TimeoutExpired:
        p.kill()
    print("qemu rmi test: screenshots in", OUT)
    print("serial log:", SERIAL)


if __name__ == "__main__":
    main()
