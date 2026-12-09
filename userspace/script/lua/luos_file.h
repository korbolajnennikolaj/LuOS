// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// luos_file.h — the stdio shim of the Lua port.
//
// In the kernel this header declared a FILE* implementation on top of the
// kernel VFS (luos_file.c).  In ring 3 the same role is played by the
// freestanding libc of the RMI servants (userspace/rmi/libc): its stdio.h
// has FILE, fopen/fread/fwrite/..., and fds 0/1/2 are the console of the
// process, so Lua's io library gets the same line editor and the same
// screen output the kernel shell has.

#ifndef LUOS_FILE_H
#define LUOS_FILE_H

#include <stdio.h>
#include <unistd.h>

#include <stddef.h>

#ifndef EOF
#define EOF (-1)
#endif

#ifndef BUFSIZ
#define BUFSIZ 512
#endif

#ifndef FILENAME_MAX
#define FILENAME_MAX 256
#endif

#ifndef FOPEN_MAX
#define FOPEN_MAX 8
#endif

#ifndef TMP_MAX
#define TMP_MAX 25
#endif

#ifndef L_tmpnam
#define L_tmpnam 20
#endif

#ifndef _IOFBF
#define _IOFBF 0
#endif
#ifndef _IOLBF
#define _IOLBF 1
#endif
#ifndef _IONBF
#define _IONBF 2
#endif

#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif

FILE *freopen(const char *path, const char *mode, FILE *stream);
int fgetc(FILE *stream);
int fputc(int c, FILE *stream);
int ungetc(int c, FILE *stream);
void rewind(FILE *stream);
void clearerr(FILE *stream);
FILE *tmpfile(void);
char *tmpnam(char *s);

#define getc(f) fgetc(f)
#define putc(c, f) fputc((c), (f))

static inline FILE *popen(const char *cmd, const char *mode) {
    (void)cmd; (void)mode; return (FILE *)0;
}
static inline int pclose(FILE *stream) {
    (void)stream; return -1;
}

#endif
