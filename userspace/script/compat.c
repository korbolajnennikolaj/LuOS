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

FILE *freopen(const char *path, const char *mode, FILE *f) {
    if (!path || !mode || !f) return NULL;
    int flags;
    if (mode[0] == 'r') flags = O_RDONLY;
    else if (mode[0] == 'w') flags = O_WRONLY | O_CREAT | O_TRUNC;
    else if (mode[0] == 'a') flags = O_WRONLY | O_CREAT | O_APPEND;
    else return NULL;
    int fd = open(path, flags, 0644);
    if (fd < 0) return NULL;
    close(f->fd);
    f->fd = fd;
    f->mode = flags;
    f->eof = 0;
    f->err = 0;
    return f;
}

void rewind(FILE *f) {
    if (!f) return;
    (void)fseek(f, 0, SEEK_SET);
    f->eof = 0;
    f->err = 0;
}

void clearerr(FILE *f) {
    if (!f) return;
    f->eof = 0;
    f->err = 0;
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
