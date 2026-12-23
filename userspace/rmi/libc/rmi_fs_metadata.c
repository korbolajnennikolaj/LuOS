// SPDX-License-Identifier: MIT
#include <dirent.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "rmi_libc.h"

#define CURRENT_DIRECTORY (-100)
#define NOFOLLOW_LINK 0x100
#define EMPTY_PATH 0x1000

static rmi_space_t fs;
static rmi_value_t integer(int64_t x) {
    rmi_value_t v = {0}; v.type = RMI_INT; v.u.i = x; return v;
}

static int bytes(const char *op, rmi_value_t *args, int n, void *dst,
                 size_t cap, size_t *got) {
    rmi_value_t out = {0};
    int count = 0;
    int r = rmi_call(rmi_libc_space(&fs, "fs"), op, args, n, &out, 1, &count);
    if (r) return rmi_libc_fail(r);
    if (count != 1 || out.type != RMI_BYTES || out.u.b.len > cap ||
        (out.u.b.len && !out.u.b.data)) { errno = EIO; return -1; }
    if (out.u.b.len) memcpy(dst, out.u.b.data, out.u.b.len);
    *got = out.u.b.len;
    return 0;
}

static int get_metadata(const char *op, rmi_value_t *args, int n, struct stat *s) {
    if (!s) { errno = EFAULT; return -1; }
    uint64_t v[16];
    size_t got;
    if (bytes(op, args, n, v, sizeof(v), &got)) return -1;
    if (got != sizeof(v) || v[3] > UINT32_MAX || v[4] > UINT32_MAX ||
        v[5] > UINT32_MAX || v[11] >= 1000000000 || v[13] >= 1000000000 ||
        v[15] >= 1000000000) { errno = EIO; return -1; }
    *s = (struct stat){ .st_dev=v[0], .st_ino=v[1], .st_nlink=v[2],
        .st_mode=v[3], .st_uid=v[4], .st_gid=v[5], .st_rdev=v[6],
        .st_size=v[7], .st_blksize=v[8], .st_blocks=v[9],
        .st_atim={(int64_t)v[10],(long)v[11]}, .st_mtim={(int64_t)v[12],(long)v[13]},
        .st_ctim={(int64_t)v[14],(long)v[15]} };
    return 0;
}
int fstat(int fd, struct stat *s) {
    if (fd < 0) { errno=EBADF; return -1; }
    rmi_value_t a=integer(fd);
    int r=get_metadata("metadata_fd",&a,1,s);
    if (r && errno==ENOENT) errno=EBADF;
    return r;
}
int fstatat(int dir, const char *path, struct stat *s, int flags) {
    if (flags & ~(NOFOLLOW_LINK | EMPTY_PATH)) { errno=EINVAL; return -1; }
    if (!path) { errno=EFAULT; return -1; }
    if (!*path) {
        if (!(flags & EMPTY_PATH)) { errno=ENOENT; return -1; }
        if (dir != CURRENT_DIRECTORY) return fstat(dir,s);
        path=".";
    }
    rmi_value_t a[3] = {integer(dir), {0}, integer(!!(flags & NOFOLLOW_LINK))};
    a[1].type=RMI_STR; a[1].u.s=path;
    return get_metadata("metadata_at",a,3,s);
}
int stat(const char *path,struct stat *s) { return fstatat(CURRENT_DIRECTORY,path,s,0); }
int lstat(const char *path,struct stat *s) { return fstatat(CURRENT_DIRECTORY,path,s,NOFOLLOW_LINK); }
/* 64-bit-file aliases have the identical layout on the x86-64 target. */
extern __typeof(stat) stat64 __attribute__((alias("stat")));
extern __typeof(lstat) lstat64 __attribute__((alias("lstat")));
extern __typeof(fstat) fstat64 __attribute__((alias("fstat")));
extern __typeof(fstatat) fstatat64 __attribute__((alias("fstatat")));

struct rmi_directory {
    int fd;
    size_t pos, size;
    struct dirent entry;
    unsigned char page[4096];
};
DIR *fdopendir(int fd) {
    struct stat s;
    if (fstat(fd,&s)) return NULL;
    if (!S_ISDIR(s.st_mode)) { errno=ENOTDIR; return NULL; }
    DIR *d=calloc(1,sizeof(*d));
    if (!d) { errno=ENOMEM; return NULL; }
    d->fd=fd; return d;
}
DIR *opendir(const char *path) {
    int fd=open(path,O_RDONLY|O_DIRECTORY);
    if (fd<0) return NULL;
    DIR *d=fdopendir(fd);
    if (!d) { int err=errno; close(fd); errno=err; }
    return d;
}
int dirfd(DIR *d) { if (!d) { errno=EBADF; return -1; } return d->fd; }
struct dirent *readdir(DIR *d) {
    if (!d) { errno=EBADF;return NULL; }
    if (d->pos==d->size) {
        rmi_value_t a=integer(d->fd);
        d->pos=d->size=0;
        if (bytes("dir_page",&a,1,d->page,sizeof(d->page),&d->size) || !d->size)
            return NULL;
    }
    const size_t hdr=offsetof(struct dirent,d_name), rem=d->size-d->pos;
    uint16_t reclen;
    const unsigned char *p=d->page+d->pos;
    if (rem<hdr+1) goto bad;
    memcpy(&reclen,p+offsetof(struct dirent,d_reclen),sizeof(reclen));
    if (reclen<=hdr || reclen>rem) goto bad;
    size_t len=strnlen((const char *)p+hdr,reclen-hdr);
    if (len>=reclen-hdr || len>=sizeof(d->entry.d_name)) goto bad;
    memset(&d->entry,0,sizeof(d->entry));
    memcpy(&d->entry,p,hdr+len+1);
    d->pos+=reclen;
    return &d->entry;
bad:
    d->pos=d->size; errno=EIO;return NULL;
}
extern __typeof(readdir) readdir64 __attribute__((alias("readdir")));
int closedir(DIR *d) {
    if (!d) { errno=EBADF;return -1; }
    int fd=d->fd;free(d);return close(fd);
}
