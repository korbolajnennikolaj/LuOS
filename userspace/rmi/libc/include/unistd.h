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

/* Selected configuration selectors match the x86-64 GNU profile. */
#define _SC_OPEN_MAX 4
#define _SC_CLK_TCK 2
#define _SC_PAGESIZE 30
#define _SC_PAGE_SIZE _SC_PAGESIZE
#define _SC_NPROCESSORS_CONF 83
#define _SC_NPROCESSORS_ONLN 84
#define _SC_PHYS_PAGES 85
#define _SC_AVPHYS_PAGES 86
#define _SC_LEVEL1_DCACHE_LINESIZE 190
long sysconf(int name);

int open(const char *path, int flags, ...);
#define AT_FDCWD (-100)
#define AT_SYMLINK_NOFOLLOW 0x100
#define AT_REMOVEDIR 0x200
#define F_DUPFD 0
#define F_GETFD 1
#define F_SETFD 2
#define F_GETFL 3
#define F_SETFL 4
#define F_DUPFD_CLOEXEC 1030
#define FD_CLOEXEC 1
int fcntl(int fd,int cmd,...);
int openat(int dirfd,const char *path,int flags,...);
int unlinkat(int dirfd,const char *path,int flags);
long readlink(const char *path,char *dst,size_t size);
long readlinkat(int dirfd,const char *path,char *dst,size_t size);
long pread(int fd,void *buf,size_t count,long offset);
long pwrite(int fd,const void *buf,size_t count,long offset);
int fsync(int fd);
int fdatasync(int fd);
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
int getentropy(void *buf,size_t len);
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
