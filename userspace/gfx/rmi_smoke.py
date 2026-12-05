# rmi_smoke.py — the typed rmi modules of LuOS MicroPython (run /rmi_smoke.py)
#
# Every kernel space has a module under `rmi` with the functions and the
# variables of that space; variables are zero-argument functions.
# An RMI error raises RuntimeError, the helper below only prints it.
# The script only reads state (nothing is spawned, written or switched),
# so it is safe to run in a running system.

import rmi


def show(label, f, *args):
    try:
        print("%-10s %s" % (label, f(*args)))
    except Exception as e:  # RuntimeError from RMI
        print("%-10s error: %s" % (label, e))


def count_lines(text):
    n = 0
    for line in text.split("\n"):
        if line:
            n += 1
    return n


show("self", lambda: rmi.process.self())
show("uptime", lambda: "%d ms" % rmi.time.uptime_ms())
show("cwd", rmi.fs.getcwd)
show("console", lambda: "%d bytes written" % rmi.console.write("rmi_smoke.py: console.write works\n"))
show("display", lambda: "%dx%d" % (rmi.display.width(), rmi.display.height()))
show("processes", lambda: "%d processes" % count_lines(rmi.process.list()))
show("/", lambda: "%d entries" % count_lines(rmi.fs.list("/")))

print("rmi_smoke.py done")
