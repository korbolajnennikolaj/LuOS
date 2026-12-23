// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// compat.c — the few C library pieces Lua needs that the freestanding
// RMI libc (userspace/rmi/libc) does not have yet.  Everything here is
// built on the libc that is there: read/write/lseek on the file
// descriptors of the process.

#include <stdio.h>
#include <unistd.h>

#include <stdlib.h>
#include <string.h>
#include <time.h>

void rewind(FILE *f) {
    if (!f) return;
    (void)fseek(f, 0, SEEK_SET);
    clearerr(f);
}

FILE *tmpfile(void) { return NULL; }

char *tmpnam(char *s) {
    static char name[] = "/tmp/luosXXXXXX";
    if (!s) return name;
    strcpy(s, name);
    return s;
}

char *setlocale(int category, const char *locale) {
    (void)category;
    (void)locale;
    return (char *)"C";
}
