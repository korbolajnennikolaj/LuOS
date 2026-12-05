// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// script_servant.c — the process that hosts the Lua and Python
// implementations of RMI spaces.
//
// The kernel starts this image (as /rmi-script-servant) for a space whose
// .rmi names a Lua or Python script, with the name of the space as argv[1].
// The process contains no interpreter of its own: SCRIPT_ATTACH makes it
// the servant of the space, and every SCRIPT_SERVE then hands its thread to
// the kernel for one queued piece of work (the load of the script, a call,
// an event or a completion), which the kernel runs in the interpreter of
// this process.  The script code therefore runs under the pid of this
// process, on its own stack: rmi.process.self() shows that pid, and a
// script that blocks or fails neither blocks nor crashes its caller.
//
// Every Lua space gets a process of its own.  All Python spaces share one
// such process, because the kernel has a single MicroPython interpreter.

#include "rmi_sys.h"

int main(int argc, char **argv) {
    if (argc < 2 || !argv[1] || !argv[1][0]) return 2;

    struct rmi_msg m;
    rmi_msg_init(&m, RMI_OP_SCRIPT_ATTACH);
    for (int i = 0; argv[1][i] && i < (int)sizeof(m.name) - 1; i++) m.name[i] = argv[1][i];
    if (rmi_doorbell(&m) != RMI_OK) return 3;

    for (;;) {
        rmi_msg_init(&m, RMI_OP_SCRIPT_SERVE);
        m.timeout_ms = RMI_WAIT_FOREVER;
        int r = rmi_doorbell(&m);
        /* RMI_OK: one request was run, go on.  Anything else ends the
         * process: the space has no servant any more (NOTLOADED) or the
         * process is being stopped (INTR). */
        if (r != RMI_OK) return 0;
    }
}
