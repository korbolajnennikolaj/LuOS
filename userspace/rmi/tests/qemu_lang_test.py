#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

import os
import socket
import subprocess
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
TOOLS = os.environ.get("LUOS_TOOLS", "/home/z/my-project/work/tools")
QEMU = os.environ.get("QEMU", TOOLS + "/sysroot/usr/bin/qemu-system-x86_64")
BIOS = os.environ.get("QEMU_BIOS", TOOLS + "/sysroot/usr/share/qemu")
ISO = os.environ.get("ISO", ROOT + "/LuOS_limine.iso")
OUT = os.environ.get("QEMU_OUT", "/tmp/luos-qemu-lang")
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
    raise ValueError(c)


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
           "-display", "none", "-serial", "file:" + SERIAL,
           "-monitor", "unix:" + SOCK + ",server,nowait", "-pidfile", OUT + ".pid"]
    cmd += os.environ.get("QEMU_EXTRA", "").split()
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
        time.sleep(0.5)

    time.sleep(14)
    for name, line, wait in [
        ("lua", "lua-run print(rmi.version())", 2),
        ("lua_list", "lua-run print(#rmi.list())", 2),
        ("lua_var", "lua-run local g=rmi.import(rmi.GLOBAL,'x');rmi.var(g,'y',rmi.INT,3,rmi.PUBLIC_RW);print(rmi.get(g,'y'))", 3),
        ("python", "python-run import rmi;print(rmi.version())", 2),
        ("python_get", "python-run import rmi;k=rmi.import_space(rmi.NAMED,'kernel');print(rmi.get(k,'version'))", 3),
        ("python_list", "python-run import rmi;print(rmi.list())", 2),
        ("python_var", "python-run import rmi;g=rmi.import_space(rmi.GLOBAL,'py');rmi.var(g,'z',rmi.INT,7,rmi.PUBLIC_RW);print(rmi.get(g,'z'))", 3),
        ("python_set", "python-run import rmi;g=rmi.import_space(rmi.GLOBAL,'py');rmi.set(g,'z',9);print(rmi.get(g,'z'))", 3),
        ("python_call", "python-run import rmi;print(rmi.call(rmi.import_space(rmi.NAMED,'kernel'),'version'))", 3),
        ("gl_sig", "rmi call gpu gl_sig glClearColor", 1),
        ("vk_sig", "rmi call gpu vk_sig vkCreateInstance", 1),
        ("gpu_info", "rmi call gpu api_info", 1),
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
    print("qemu language test: screenshots in", OUT)
    print("serial log:", SERIAL)


if __name__ == "__main__":
    main()
