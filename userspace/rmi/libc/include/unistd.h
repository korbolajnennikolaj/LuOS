// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#ifndef RMI_UNISTD_H
#define RMI_UNISTD_H

#ifdef __cplusplus
extern "C" {
#endif

extern char **environ;

#include <stddef.h>

typedef long ssize_t;
typedef long off_t;

#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR 2
#define O_CREAT 0100
#define O_EXCL 0200
#define O_TRUNC 01000
#define O_APPEND 02000
#define O_DIRECTORY 0200000

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

int open(const char *path, int flags, ...);
int close(int fd);
long read(int fd, void *buf, size_t n);
long write(int fd, const void *buf, size_t n);
long lseek(int fd, long off, int whence);
int unlink(const char *path);
int rmdir(const char *path);
int mkdir(const char *path, unsigned int mode);
int rename(const char *from, const char *to);
int chdir(const char *path);
int getpid(void);
int access(const char *path, int mode);
int isatty(int fd);
int ftruncate(int fd, long len);

#define F_OK 0
#define X_OK 1
#define W_OK 2
#define R_OK 4
char *getcwd(char *buf, size_t cap);
unsigned int sleep(unsigned int seconds);
void _exit(int code) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif

#endif
