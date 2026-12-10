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

static int pb_char = -1;
static int pb_fd = -1;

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
    f->eof = 0;
    f->err = 0;
    return f;
}

int fgetc(FILE *f) {
    if (!f) return EOF;
    if (pb_char >= 0 && pb_fd == f->fd) {
        int c = pb_char;
        pb_char = -1;
        return c;
    }
    unsigned char c;
    long r = read(f->fd, &c, 1);
    if (r <= 0) {
        if (r == 0) f->eof = 1;
        else f->err = 1;
        return EOF;
    }
    return (int)c;
}

int fputc(int c, FILE *f) {
    if (!f) return EOF;
    unsigned char ch = (unsigned char)c;
    long r = write(f->fd, &ch, 1);
    if (r <= 0) {
        f->err = 1;
        return EOF;
    }
    return (int)ch;
}

int ungetc(int c, FILE *f) {
    /* The console stream cannot push a character back into the kernel
     * editor; remember it for the next read instead. */
    if (c == EOF || !f) return EOF;
    pb_char = (unsigned char)c;
    pb_fd = f->fd;
    return (unsigned char)c;
}

void rewind(FILE *f) {
    if (!f) return;
    lseek(f->fd, 0, SEEK_SET);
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
