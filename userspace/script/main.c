// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// main.c — entry point of the ring-3 script runtime (/rmi-script-servant).
//
// argv[1] is the name of the space the kernel started this process for.
// The process attaches to it, answers the "@load" request the kernel is
// waiting for (loading the script of a .rmi space, or exporting the
// service functions of a luos.script.* reservation) and then serves the
// requests of that space until it is stopped.

#include "script.h"

#include "rmi_sys.h"
#include "micropython/mp_luos.h"

#include <stdio.h>
#include <string.h>

rmi_space_t script_self_space;
char script_impl_path[RMI_PATH_MAX];

static uint8_t io_buf[RMI_MSG_BUF_MAX];

int main(int argc, char **argv) {
    if (argc < 2 || !argv[1] || !argv[1][0]) return 2;

    if (strcmp(argv[1], "--python-worker") == 0) return mp_luos_worker(argc - 2, argv + 2);

    script_self_space = rmi_attach(argv[1]);
    if (!script_self_space) return 3;
    script_track_space(script_self_space);

    struct rmi_space_info info;
    memset(&info, 0, sizeof(info));
    if (rmi_info(script_self_space, &info) != RMI_OK) return 4;

    int service = (info.lang == RMI_LANG_NONE);
    script_active_lang = info.lang;
    if (service) {
        /* luos.script.lua / luos.script.python: the name of the reservation
         * tells the runtime which interpreter the shell wants. */
        size_t n = strlen(info.name);
        if (n >= 4 && strcmp(info.name + n - 4, ".lua") == 0) script_service_lang = RMI_LANG_LUA;
        else script_service_lang = RMI_LANG_PYTHON;
        script_active_lang = script_service_lang;
        if (script_service_export(script_self_space) != RMI_OK) return 5;
    }

    /* Answer the load request the kernel is waiting for.  A script space
     * loads its implementation here; a service space has exported its
     * functions above. */
    for (;;) {
        struct rmi_msg m;
        int r = script_recv(script_self_space, RMI_WAIT_FOREVER, &m, io_buf, sizeof(io_buf));
        if (r != RMI_OK) return 6;
        if (strcmp(m.name, "@load") == 0) {
            int status = RMI_OK;
            if (!service) {
                snprintf(script_impl_path, sizeof(script_impl_path), "%s", info.impl);
                status = script_servant_load(script_impl_path);
                if (status != RMI_OK)
                    printf("rmi-script: cannot load '%s' (%s)\n", script_impl_path, rmi_strerror(status));
            }
            script_reply(script_self_space, (uint32_t)m.aux[0], status, NULL, 0);
            break;
        }
        /* Anything else before the load is answered cannot be served yet. */
        script_reply(script_self_space, (uint32_t)m.aux[0], RMI_ERR_BUSY, NULL, 0);
    }

    script_serve_loop(script_self_space);
    return 0;
}
