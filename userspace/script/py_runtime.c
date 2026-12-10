// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// py_runtime.c — the MicroPython half of the ring-3 script runtime.
//
// The shell asks for a session with begin/end and runs chunks with
// dostring/loadfile/eval; a .rmi space with @lang python is loaded by
// script_py_load_script() (modrmi.c) and its globals stay up for the
// callbacks the script exported.

#include "script.h"

#include "micropython/mp_luos.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int py_session;

int script_py_begin(void) {
    int r = mp_luos_init();
    if (r == 0) py_session = 1;
    return r;
}

void script_py_end(void) {
    script_export_clear_all();
    mp_luos_deinit();
    py_session = 0;
}

/* Runs one chunk in a runtime of its own when no session is up (python-run,
 * python-file), exactly as the shell used to start one per command. */
static int run_once(const char *code) {
    int owned = !py_session;
    if (owned && mp_luos_init() != 0) return -1;
    int r = mp_luos_exec_str(code);
    if (owned) {
        script_export_clear_all();
        mp_luos_deinit();
    }
    return r;
}

int script_py_dostring(const char *code) {
    if (!code) return -1;
    return run_once(code);
}

int script_py_loadfile(const char *path, char *err, size_t err_cap) {
    if (!path) return -1;
    if (err && err_cap) err[0] = '\0';
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        if (err && err_cap) snprintf(err, err_cap, "cannot open '%s'", path);
        return -1;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        if (err && err_cap) snprintf(err, err_cap, "cannot read '%s'", path);
        return -1;
    }
    long size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (size < 0 || (unsigned long)size > (8u * 1024u * 1024u)) {
        fclose(fp);
        if (err && err_cap) snprintf(err, err_cap, "'%s' is too large to load", path);
        return -1;
    }
    char *src = (char *)malloc((size_t)size + 1);
    if (!src) {
        fclose(fp);
        if (err && err_cap) snprintf(err, err_cap, "out of memory loading '%s'", path);
        return -1;
    }
    size_t got = 0;
    while (got < (size_t)size) {
        size_t n = fread(src + got, 1, (size_t)size - got, fp);
        if (n == 0) break;
        got += n;
    }
    fclose(fp);
    src[got] = '\0';
    int r = run_once(src);
    free(src);
    return r;
}

int script_py_eval(const char *line) {
    if (!line) return -1;
    return run_once(line);
}

const char *script_py_version(void) { return mp_luos_version_string(); }
