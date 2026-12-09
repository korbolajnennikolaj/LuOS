// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#ifndef SHELL_SCRIPT_H
#define SHELL_SCRIPT_H

#include <stddef.h>
#include <stdint.h>

/* The interpreters of LuOS run in ring 3 (userspace/script).  The shell
 * talks to them through the RMI reservation luos.script.<lang>: the first
 * call starts /rmi-script-servant, which exports begin/end/dostring/
 * loadfile/eval/version, and every command of the shell is one call into
 * that service.  Nothing else changes for the user: the same commands,
 * the same output, the same scripts. */

/* 0 when the runtime of `lang` ("lua" or "python") is up. */
int shell_script_probe(const char *lang);

int shell_script_begin(const char *lang);
void shell_script_end(const char *lang);
int shell_script_dostring(const char *lang, const char *code);
/* Runs a file in a state of its own.  Returns 0 on success; on failure the
 * message of the interpreter is copied into err. */
int shell_script_loadfile(const char *lang, const char *path, char *err, size_t err_cap);
int shell_script_eval(const char *lang, const char *line);
const char *shell_script_version(const char *lang);

#endif
