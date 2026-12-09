// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// shell_script.c — the shell side of the ring-3 interpreters.
//
// The kernel no longer contains Lua or MicroPython.  Both live in one
// static ELF, /rmi-script-servant, which the kernel starts the first time
// a script command runs.  The process exports begin/end/dostring/loadfile/
// eval/version into a luos.script.<lang> reservation; this file starts it,
// waits until it is up and forwards the commands of the shell.
//
// A call into the interpreter may run for as long as the script runs
// (a REPL, io.read(), a long loop): the shell waits without a timeout,
// exactly as the in-kernel interpreter used to run on the shell thread.

#include "shell_script.h"

#include "components/RMI/rmi_internal.h"
#include "components/logger.h"
#include "kernel/scheduler/scheduler.h"

#include <stdio.h>
#include <string.h>

#define SCRIPT_SERVANT RMI_SCRIPT_SERVANT

struct script_service {
    const char *lang;
    const char *space;
    rmi_space_t handle;
};

static struct script_service services[] = {
    {"lua", "luos.script.lua", 0},
    {"python", "luos.script.python", 0},
    {NULL, NULL, 0},
};

static struct script_service *service_for(const char *lang) {
    if (!lang) return NULL;
    for (int i = 0; services[i].lang; i++)
        if (strcmp(services[i].lang, lang) == 0) return &services[i];
    return NULL;
}

static int call(rmi_space_t h, const char *fn, const rmi_value_t *args, int nargs, rmi_value_t *ret, int cap,
                int *nret) {
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return RMI_ERR_NOENT;
    int r = rmi_servant_call_timeout(sp, fn, RMI_PRINCIPAL_KERNEL, args, nargs, ret, cap, nret, RMI_WAIT_FOREVER);
    rmi_space_unref(sp);
    return r;
}

static int call0(rmi_space_t h, const char *fn) {
    rmi_value_t ret[RMI_MAX_RET];
    int nret = 0;
    int r = call(h, fn, NULL, 0, ret, RMI_MAX_RET, &nret);
    for (int i = 0; i < nret; i++) rmi_value_free(&ret[i]);
    return r;
}

static int call_str(rmi_space_t h, const char *fn, const char *s) {
    rmi_value_t args[1], ret[RMI_MAX_RET];
    int nret = 0;
    memset(args, 0, sizeof(args));
    memset(ret, 0, sizeof(ret));
    args[0].type = RMI_STR;
    args[0].u.s = s;
    int r = call(h, fn, args, 1, ret, RMI_MAX_RET, &nret);
    for (int i = 0; i < nret; i++) rmi_value_free(&ret[i]);
    return r;
}

/* Starts the runtime of a service and waits until its functions are
 * exported (the load request of the space is answered after that). */
static int service_start(struct script_service *svc) {
    if (svc->handle) {
        struct rmi_space *sp = rmi_space_ref(svc->handle);
        int up = sp && sp->srv && sp->srv->alive && sp->srv->attached;
        rmi_space_unref(sp);
        if (up) return RMI_OK;
        svc->handle = 0;
    }

    rmi_space_t h = rmi_import(RMI_GLOBAL, svc->space);
    if (!h) return RMI_ERR_NOENT;
    struct rmi_space *sp = rmi_space_ref(h);
    if (!sp) return RMI_ERR_NOENT;

    /* The servant image is the implementation of the reservation: the
     * attach of the process checks the image the kernel started for it. */
    uint64_t f = rmi_space_lock(sp);
    if (!sp->impl[0]) snprintf(sp->impl, sizeof(sp->impl), "%s", SCRIPT_SERVANT);
    rmi_space_unlock(sp, f);

    int r = rmi_servant_start_image(sp, SCRIPT_SERVANT);
    if (r == RMI_OK) r = rmi_servant_load(sp);
    rmi_space_unref(sp);
    if (r != RMI_OK) {
        LOG_WARNING("shell: cannot start the %s runtime (%s)", svc->lang, rmi_strerror(r));
        return r;
    }
    svc->handle = h;
    return RMI_OK;
}

int shell_script_probe(const char *lang) {
    struct script_service *svc = service_for(lang);
    if (!svc) return -1;
    if (service_start(svc) != RMI_OK) return -1;
    if (call0(svc->handle, "begin") != RMI_OK) return -1;
    call0(svc->handle, "end");
    return 0;
}

int shell_script_begin(const char *lang) {
    struct script_service *svc = service_for(lang);
    if (!svc) return -1;
    if (service_start(svc) != RMI_OK) return -1;
    return call0(svc->handle, "begin") == RMI_OK ? 0 : -1;
}

void shell_script_end(const char *lang) {
    struct script_service *svc = service_for(lang);
    if (!svc || !svc->handle) return;
    call0(svc->handle, "end");
}

int shell_script_dostring(const char *lang, const char *code) {
    struct script_service *svc = service_for(lang);
    if (!svc || !code) return -1;
    if (service_start(svc) != RMI_OK) return -1;
    rmi_value_t args[1], ret[RMI_MAX_RET];
    int nret = 0;
    memset(args, 0, sizeof(args));
    memset(ret, 0, sizeof(ret));
    args[0].type = RMI_STR;
    args[0].u.s = code;
    int r = call(svc->handle, "dostring", args, 1, ret, RMI_MAX_RET, &nret);
    int status = r == RMI_OK ? 0 : -1;
    if (r == RMI_OK && nret >= 1) status = (int)ret[0].u.i;
    for (int i = 0; i < nret; i++) rmi_value_free(&ret[i]);
    return status;
}

int shell_script_loadfile(const char *lang, const char *path, char *err, size_t err_cap) {
    struct script_service *svc = service_for(lang);
    if (!svc || !path) return -1;
    if (err && err_cap) err[0] = '\0';
    if (service_start(svc) != RMI_OK) {
        if (err && err_cap) snprintf(err, err_cap, "the %s runtime did not start", lang);
        return -1;
    }
    rmi_value_t args[1], ret[RMI_MAX_RET];
    int nret = 0;
    memset(args, 0, sizeof(args));
    memset(ret, 0, sizeof(ret));
    args[0].type = RMI_STR;
    args[0].u.s = path;
    int r = call(svc->handle, "loadfile", args, 1, ret, RMI_MAX_RET, &nret);
    int status = -1;
    if (r == RMI_OK && nret >= 1) status = (int)ret[0].u.i;
    if (r == RMI_OK && nret >= 2 && ret[1].type == RMI_STR && ret[1].u.s && err && err_cap)
        snprintf(err, err_cap, "%s", ret[1].u.s);
    for (int i = 0; i < nret; i++) rmi_value_free(&ret[i]);
    return status;
}

int shell_script_eval(const char *lang, const char *line) {
    struct script_service *svc = service_for(lang);
    if (!svc || !line) return -1;
    if (service_start(svc) != RMI_OK) return -1;
    return call_str(svc->handle, "eval", line) == RMI_OK ? 0 : -1;
}

const char *shell_script_version(const char *lang) {
    static char buf[64];
    struct script_service *svc = service_for(lang);
    if (!svc) return NULL;
    if (service_start(svc) != RMI_OK) return NULL;
    rmi_value_t ret[RMI_MAX_RET];
    int nret = 0;
    memset(ret, 0, sizeof(ret));
    int r = call(svc->handle, "version", NULL, 0, ret, RMI_MAX_RET, &nret);
    if (r == RMI_OK && nret >= 1 && ret[0].type == RMI_STR && ret[0].u.s)
        snprintf(buf, sizeof(buf), "%s", ret[0].u.s);
    for (int i = 0; i < nret; i++) rmi_value_free(&ret[i]);
    return buf[0] ? buf : NULL;
}
