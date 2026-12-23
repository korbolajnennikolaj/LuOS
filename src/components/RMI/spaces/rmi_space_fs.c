// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/Memory/heap.h"
#include "fs/fs.h"
#include "kernel/proc/linux_abi.h"
#include "kernel/proc/process.h"
#include "kernel/proc/vfs.h"
#include "kernel/programs/service_root_fs.h"
#include "kernel/rootfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RMI_FS_MAX_READ 60000

static int ret_int(rmi_value_t *ret, int cap, int64_t v) {
    if (cap < 1) return RMI_ERR_TOOBIG;
    rmi_value_clear(&ret[0]);
    ret[0].type = RMI_INT;
    ret[0].u.i = v;
    return 1;
}

static int ret_str(rmi_value_t *ret, int cap, const char *s) {
    if (cap < 1) return RMI_ERR_TOOBIG;
    int r = rmi_value_set_str(&ret[0], s);
    return r == RMI_OK ? 1 : r;
}

static int ret_bytes(rmi_value_t *ret, int cap, const void *data, uint32_t len) {
    if (cap < 1) return RMI_ERR_TOOBIG;
    int r = rmi_value_set_bytes(&ret[0], data, len);
    return r == RMI_OK ? 1 : r;
}

static const char *arg_str(const rmi_value_t *a, int n, int i, const char *def) {
    if (!a || i >= n || i < 0 || a[i].type != RMI_STR || !a[i].u.s) return def;
    return a[i].u.s;
}

static int64_t arg_int(const rmi_value_t *a, int n, int i, int64_t def) {
    if (!a || i >= n || i < 0) return def;
    if (a[i].type == RMI_INT || a[i].type == RMI_BOOL) return a[i].u.i;
    if (a[i].type == RMI_FLOAT) return (int64_t)a[i].u.f;
    return def;
}

static int fs_err(int e) {
    if (e >= 0) return e;
    switch (-e) {
        case LX_ENOENT: return RMI_ERR_NOENT;
        case LX_EACCES: case LX_EPERM: return RMI_ERR_ACCESS;
        case LX_EEXIST: return RMI_ERR_EXIST;
        case LX_EINVAL: return RMI_ERR_INVAL;
        case LX_ENOMEM: return RMI_ERR_NOMEM;
        case LX_ENOSPC: return RMI_ERR_TOOBIG;
        case LX_EISDIR: case LX_ENOTDIR: case LX_ENOTEMPTY: case LX_EBUSY: return RMI_ERR_BUSY;
        default: return RMI_ERR_IO;
    }
}

static int abs_path(const char *path, char *out, size_t cap) {
    if (!path || !path[0]) return RMI_ERR_INVAL;
    struct process *p = rmi_caller();
    if (p) {
        int r = vfs_abs_path(p, LX_AT_FDCWD, path, out, cap);
        return r ? fs_err(r) : RMI_OK;
    }
    rootfs_normalize_path(path, out, cap);
    return RMI_OK;
}

static int f_open(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *p = rmi_caller();
    if (!p) return RMI_ERR_PERM;
    const char *path = arg_str(a, n, 0, NULL);
    if (!path) return RMI_ERR_INVAL;
    uint32_t flags = (uint32_t)arg_int(a, n, 1, LX_O_RDONLY);
    uint32_t mode = (uint32_t)arg_int(a, n, 2, 0644);
    uint32_t allowed = LX_O_ACCMODE | LX_O_CREAT | LX_O_EXCL | LX_O_TRUNC | LX_O_APPEND | LX_O_NONBLOCK |
                       LX_O_DIRECTORY | LX_O_NOFOLLOW;
    flags &= allowed;
    char abs[PROC_PATH_MAX];
    int r = abs_path(path, abs, sizeof(abs));
    if (r) return r;
    struct ufile *f = NULL;
    int vr = vfs_open(abs, flags, mode, &f);
    if (vr) return fs_err(vr);
    int fd = fd_install(p, f, 3, false);
    if (fd < 0) {
        ufile_put(f);
        return RMI_ERR_NOSPACE;
    }
    return ret_int(ret, cap, fd);
}

/* Descriptor numbers are always resolved in the calling process. */
static int f_file_lock(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    struct process *p = rmi_caller();
    if (!p) return RMI_ERR_PERM;
    if (!a || n != 1 || a[0].type != RMI_INT || !ret || cap < 1) return RMI_ERR_INVAL;
    if (a[0].u.i < 0 || a[0].u.i >= PROC_MAX_FDS) return RMI_ERR_BADFD;
    struct ufile *f = fd_get(p, (int)a[0].u.i);
    if (!f) return RMI_ERR_BADFD;
    int r = vfs_file_lock(f, (enum file_lock_action)(uintptr_t)ctx);
    ufile_put(f);
    if (r == -LX_EAGAIN) return RMI_ERR_AGAIN;
    if (r == -LX_EOPNOTSUPP) return RMI_ERR_NOIMPL;
    return r < 0 ? fs_err(r) : ret_int(ret, cap, r);
}

static int f_open_flags(void *ctx, const rmi_value_t *args, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *p = rmi_caller();
    if (!p) return RMI_ERR_PERM;
    if (cap < 1 || n != 1 || args[0].type != RMI_INT ||
        args[0].u.i < 0 || args[0].u.i >= PROC_MAX_FDS) return RMI_ERR_INVAL;
    struct ufile *f = fd_get(p, (int)args[0].u.i);
    if (!f) return RMI_ERR_NOENT;
    unsigned flags = __atomic_load_n(&f->flags, __ATOMIC_RELAXED);
    ufile_put(f);
    return ret_int(ret, cap, flags & (LX_O_ACCMODE | LX_O_APPEND));
}

static int f_dup_to(void *ctx, const rmi_value_t *args, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *p = rmi_caller();
    if (!p) return RMI_ERR_PERM;
    if (cap < 1 || n != 2 || args[0].type != RMI_INT || args[1].type != RMI_INT ||
        args[0].u.i < 0 || args[0].u.i >= PROC_MAX_FDS ||
        args[1].u.i < 0 || args[1].u.i >= PROC_MAX_FDS) return RMI_ERR_INVAL;
    int src = (int)args[0].u.i, dst = (int)args[1].u.i;
    struct ufile *old = NULL;
    uint64_t irq = spin_lock_irqsave(&p->fd_lock);
    struct ufile *f = p->fds[src];
    if (f && src != dst) {
        old = p->fds[dst];
        p->fds[dst] = ufile_get(f);
        p->fd_cloexec[dst] = 0;
    }
    spin_unlock_irqrestore(&p->fd_lock, irq);
    if (old) ufile_put(old);
    return f ? ret_int(ret, cap, dst) : RMI_ERR_NOENT;
}

static int f_close(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *p = rmi_caller();
    if (!p) return RMI_ERR_PERM;
    int fd = (int)arg_int(a, n, 0, -1);
    if (fd < 0) return RMI_ERR_INVAL;
    int r = fd_close(p, fd);
    return r ? RMI_ERR_NOENT : ret_int(ret, cap, 0);
}

static int f_read(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *p = rmi_caller();
    if (!p) return RMI_ERR_PERM;
    int fd = (int)arg_int(a, n, 0, -1);
    int64_t len = arg_int(a, n, 1, 4096);
    if (fd < 0 || len <= 0 || len > RMI_FS_MAX_READ) return RMI_ERR_INVAL;
    struct ufile *f = fd_get(p, fd);
    if (!f) return RMI_ERR_NOENT;
    uint8_t *buf = kmalloc((size_t)len);
    if (!buf) {
        ufile_put(f);
        return RMI_ERR_NOMEM;
    }
    int64_t got;
    if (f->ops->read) {
        got = f->ops->read(f, buf, (uint64_t)len);
    } else if (f->ops->pread) {
        got = f->ops->pread(f, buf, (uint64_t)len, f->pos);
        if (got > 0) f->pos += (uint64_t)got;
    } else {
        got = -LX_EBADF;
    }
    ufile_put(f);
    if (got < 0) {
        kfree(buf);
        return fs_err((int)got);
    }
    int r = ret_bytes(ret, cap, buf, (uint32_t)got);
    kfree(buf);
    return r;
}

static int f_write(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *p = rmi_caller();
    if (!p) return RMI_ERR_PERM;
    int fd = (int)arg_int(a, n, 0, -1);
    if (fd < 0 || n < 2 || a[1].type != RMI_BYTES) return RMI_ERR_INVAL;
    struct ufile *f = fd_get(p, fd);
    if (!f) return RMI_ERR_NOENT;
    int64_t done;
    if (f->ops->write) {
        done = f->ops->write(f, a[1].u.b.data, a[1].u.b.len);
    } else if (f->ops->pwrite) {
        done = f->ops->pwrite(f, a[1].u.b.data, a[1].u.b.len, f->pos);
        if (done > 0) f->pos += (uint64_t)done;
    } else {
        done = -LX_EBADF;
    }
    ufile_put(f);
    if (done < 0) return fs_err((int)done);
    return ret_int(ret, cap, done);
}

static int f_lseek(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *p = rmi_caller();
    if (!p) return RMI_ERR_PERM;
    int fd = (int)arg_int(a, n, 0, -1);
    int64_t off = arg_int(a, n, 1, 0);
    int whence = (int)arg_int(a, n, 2, 0);
    if (fd < 0 || whence < 0 || whence > 4) return RMI_ERR_INVAL;
    struct ufile *f = fd_get(p, fd);
    if (!f) return RMI_ERR_NOENT;
    int64_t r = f->ops->lseek ? f->ops->lseek(f, off, whence) : -LX_ESPIPE;
    ufile_put(f);
    if (r < 0) return fs_err((int)r);
    return ret_int(ret, cap, r);
}

static int f_stat(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *path = arg_str(a, n, 0, NULL);
    if (!path) return RMI_ERR_INVAL;
    char abs[PROC_PATH_MAX];
    int r = abs_path(path, abs, sizeof(abs));
    if (r) return r;
    struct lx_stat st;
    int vr = vfs_stat(abs, &st);
    if (vr) return fs_err(vr);
    char line[128];
    snprintf(line, sizeof(line), "size=%lld mode=%o dir=%d", (long long)st.st_size, (unsigned)st.st_mode,
             (st.st_mode & LX_S_IFMT) == LX_S_IFDIR ? 1 : 0);
    return ret_str(ret, cap, line);
}

static int f_list(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *path = arg_str(a, n, 0, "/");
    char abs[PROC_PATH_MAX];
    int r = abs_path(path, abs, sizeof(abs));
    if (r) return r;
    struct ufile *f = NULL;
    int vr = vfs_open(abs, LX_O_RDONLY | LX_O_DIRECTORY, 0, &f);
    if (vr) return fs_err(vr);
    if (!f->ops->getdents) {
        ufile_put(f);
        return RMI_ERR_INVAL;
    }
    size_t out_cap = 60000;
    char *out = kmalloc(out_cap);
    if (!out) {
        ufile_put(f);
        return RMI_ERR_NOMEM;
    }
    size_t used = 0;
    out[0] = '\0';
    uint8_t buf[4096];
    for (;;) {
        int64_t got = f->ops->getdents(f, buf, sizeof(buf));
        if (got <= 0) break;
        size_t off = 0;
        while (off + sizeof(struct lx_dirent64) <= (size_t)got) {
            struct lx_dirent64 *d = (struct lx_dirent64 *)(buf + off);
            if (d->d_reclen < sizeof(*d) || off + d->d_reclen > (size_t)got) break;
            size_t nl = strnlen(d->d_name, d->d_reclen - sizeof(*d));
            if (used + nl + 2 < out_cap) {
                memcpy(out + used, d->d_name, nl);
                used += nl;
                out[used++] = '\n';
            }
            off += d->d_reclen;
        }
    }
    ufile_put(f);
    out[used] = '\0';
    int rr = ret_str(ret, cap, out);
    kfree(out);
    return rr;
}

static int f_unlink(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *path = arg_str(a, n, 0, NULL);
    if (!path) return RMI_ERR_INVAL;
    char abs[PROC_PATH_MAX];
    int r = abs_path(path, abs, sizeof(abs));
    if (r) return r;
    int vr = vfs_unlink(abs, false);
    if (vr) return fs_err(vr);
    return ret_int(ret, cap, 0);
}

static int f_rmdir(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *path = arg_str(a, n, 0, NULL);
    if (!path) return RMI_ERR_INVAL;
    char abs[PROC_PATH_MAX];
    int r = abs_path(path, abs, sizeof(abs));
    if (r) return r;
    int vr = vfs_unlink(abs, true);
    if (vr) return fs_err(vr);
    return ret_int(ret, cap, 0);
}

static int f_mkdir(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *path = arg_str(a, n, 0, NULL);
    if (!path) return RMI_ERR_INVAL;
    char abs[PROC_PATH_MAX];
    int r = abs_path(path, abs, sizeof(abs));
    if (r) return r;
    int vr = vfs_mkdir(abs);
    if (vr) return fs_err(vr);
    return ret_int(ret, cap, 0);
}

/* Reject rather than silently truncate either operand during normalization. */
static int rename_path(struct process *p,const char *s,char out[PROC_PATH_MAX]) {
    if (!s || !*s) return RMI_ERR_NOENT;
    size_t len=strnlen(s,PROC_PATH_MAX);
    if (len>=PROC_PATH_MAX) return RMI_ERR_NAMETOOLONG;
    char cwd[PROC_PATH_MAX];
    proc_cwd_copy(p,cwd);
    size_t base=*s=='/' ? 0 : strlen(cwd);
    if (base && (base+len+(base==1?0u:1u)>=PROC_PATH_MAX ||
                 base+len+(base==1?0u:1u)>=FS_MAX_PATH)) return RMI_ERR_NAMETOOLONG;
    unsigned depth=0;
    for (const char *q=cwd;base && *q;q++) if (*q=='/' && q[1]) ++depth;
    for (const char *q=s;*q;) {
        while (*q=='/') ++q;
        const char *part=q;
        while (*q && *q!='/') ++q;
        size_t n=(size_t)(q-part);
        if (!n) break;
        bool dot=n==1 && *part=='.',up=n==2 && !memcmp(part,"..",2);
        if (n>FS_MAX_NAME) return RMI_ERR_NAMETOOLONG;
        if (dot || up) {
            const char *tail=q; while (*tail=='/') ++tail;
            if (!*tail) return RMI_ERR_INVAL;
            if (up && depth) --depth;
        } else if (++depth>64) return RMI_ERR_NAMETOOLONG;
    }
    return abs_path(s,out,PROC_PATH_MAX);
}

static int f_rename(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *p=rmi_caller();
    if (!p) return RMI_ERR_PERM;
    if (cap<1 || n!=2 || !a || a[0].type!=RMI_STR || a[1].type!=RMI_STR) return RMI_ERR_INVAL;
    char from[PROC_PATH_MAX],to[PROC_PATH_MAX];
    int r=rename_path(p,a[0].u.s,from);
    if (!r) r=rename_path(p,a[1].u.s,to);
    if (r) return r;
    const char *x=a[0].u.s,*y=a[1].u.s;
    if (x[strlen(x)-1]=='/' || y[strlen(y)-1]=='/') {
        struct lx_stat st;
        int sr=vfs_stat(from,&st);
        if (sr) return fs_err(sr);
        if ((st.st_mode&LX_S_IFMT)!=LX_S_IFDIR) return RMI_ERR_NOTDIR;
    }
    switch ((r=vfs_rename(from,to))) {
        case 0: return ret_int(ret,cap,0);
        case -LX_EXDEV: return RMI_ERR_XDEV;
        case -LX_ENOTDIR: return RMI_ERR_NOTDIR;
        case -LX_EISDIR: return RMI_ERR_ISDIR;
        case -LX_ENOTEMPTY: return RMI_ERR_NOTEMPTY;
        case -LX_EROFS: return RMI_ERR_ROFS;
        default: return fs_err(r);
    }
}

static int f_truncate(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *path = arg_str(a, n, 0, NULL);
    int64_t size = arg_int(a, n, 1, 0);
    if (!path || size < 0) return RMI_ERR_INVAL;
    char abs[PROC_PATH_MAX];
    int r = abs_path(path, abs, sizeof(abs));
    if (r) return r;
    struct ufile *f = NULL;
    int vr = vfs_open(abs, LX_O_WRONLY, 0, &f);
    if (vr) return fs_err(vr);
    int tr = f->ops->truncate ? f->ops->truncate(f, (uint64_t)size) : -LX_EPERM;
    ufile_put(f);
    if (tr) return fs_err(tr);
    return ret_int(ret, cap, 0);
}

static int f_ftruncate(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *p = rmi_caller();
    if (!p) return RMI_ERR_PERM;
    int fd = (int)arg_int(a, n, 0, -1);
    int64_t size = arg_int(a, n, 1, 0);
    if (fd < 0 || size < 0) return RMI_ERR_INVAL;
    struct ufile *f = fd_get(p, fd);
    if (!f) return RMI_ERR_NOENT;
    int tr = f->ops->truncate ? f->ops->truncate(f, (uint64_t)size) : -LX_EPERM;
    ufile_put(f);
    if (tr) return fs_err(tr);
    return ret_int(ret, cap, 0);
}

static int f_getcwd(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    struct process *p = rmi_caller();
    char cwd[PROC_PATH_MAX];
    proc_cwd_copy(p, cwd);
    return ret_str(ret, cap, cwd);
}

static int f_chdir(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct process *p = rmi_caller();
    if (!p) return RMI_ERR_PERM;
    const char *path = arg_str(a, n, 0, NULL);
    if (!path) return RMI_ERR_INVAL;
    char abs[PROC_PATH_MAX];
    int r = abs_path(path, abs, sizeof(abs));
    if (r) return r;
    struct lx_stat st;
    int vr = vfs_stat(abs, &st);
    if (vr) return fs_err(vr);
    if ((st.st_mode & LX_S_IFMT) != LX_S_IFDIR) return RMI_ERR_INVAL;
    proc_cwd_set(p, abs);
    return ret_int(ret, cap, 0);
}

static int f_mounts(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    char buf[2048];
    size_t o = 0;
    buf[0] = '\0';
    int count = rootfs_mount_count();
    for (int i = 0; i < count && o + 128 < sizeof(buf); i++) {
        const rootfs_mount_t *m = rootfs_mount_at(i);
        if (!m) continue;
        int w = snprintf(buf + o, sizeof(buf) - o, "%s %s %s\n", m->path, m->device, fs_type_name(m->fs.type));
        if (w > 0) o += (size_t)w;
    }
    return ret_str(ret, cap, buf);
}

static int mount_err(int r, int fs_code) {
    switch (r) {
        case ROOTFS_ERR_PARAM: return RMI_ERR_INVAL;
        case ROOTFS_ERR_NODEV: case ROOTFS_ERR_NOENT: return RMI_ERR_NOENT;
        case ROOTFS_ERR_BUSY: case ROOTFS_ERR_INUSE: return RMI_ERR_BUSY;
        case ROOTFS_ERR_NOSPACE: return RMI_ERR_NOSPACE;
        case ROOTFS_ERR_FS:
            if (fs_code == FS_ERR_PARAM) return RMI_ERR_INVAL;
            if (fs_code == FS_ERR_NOSUPP) return RMI_ERR_NOIMPL;
            if (fs_code == FS_ERR_NOMEM) return RMI_ERR_NOMEM;
            return RMI_ERR_IO;
        default: return RMI_ERR_IO;
    }
}

static int f_mount(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *dev = arg_str(a, n, 0, NULL);
    const char *point = arg_str(a, n, 1, "/");
    if (!dev || !point) return RMI_ERR_INVAL;
    int fs_err_out = 0;
    int r = rootfs_mount_device(dev, point, &fs_err_out);
    if (r) return mount_err(r, fs_err_out);
    return ret_int(ret, cap, 0);
}

static int f_umount(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *point = arg_str(a, n, 0, "/");
    if (!point) return RMI_ERR_INVAL;
    int r = rootfs_unmount_point(point);
    if (r) return mount_err(r, 0);
    return ret_int(ret, cap, 0);
}

/* Fixed-field native wire format, independent of the VFS stat structure. */
static int metadata_out(rmi_value_t *out, int cap, const struct lx_stat *s) {
    uint64_t fields[] = {s->st_dev, s->st_ino, s->st_nlink, s->st_mode, s->st_uid,
        s->st_gid, s->st_rdev, s->st_size, s->st_blksize, s->st_blocks,
        s->st_atim.tv_sec, s->st_atim.tv_nsec, s->st_mtim.tv_sec, s->st_mtim.tv_nsec,
        s->st_ctim.tv_sec, s->st_ctim.tv_nsec};
    return ret_bytes(out, cap, fields, sizeof(fields));
}

static int f_metadata(void *ctx, const rmi_value_t *a, int n, rmi_value_t *out, int cap) {
    (void)ctx;
    struct process *p = rmi_caller();
    if (!p) return RMI_ERR_PERM;
    if (cap < 1 || n != 3 || a[0].type != RMI_INT || a[1].type != RMI_STR ||
        !a[1].u.s || !*a[1].u.s || a[1].u.b.len >= PROC_PATH_MAX ||
        a[2].type != RMI_INT || (a[2].u.i != 0 && a[2].u.i != 1) ||
        (a[0].u.i != LX_AT_FDCWD && (a[0].u.i < 0 || a[0].u.i > INT32_MAX)))
        return RMI_ERR_INVAL;
    char abs[PROC_PATH_MAX];
    int r = vfs_abs_path(p, (int)a[0].u.i, a[1].u.s, abs, sizeof(abs));
    if (r) return fs_err(r);
    struct lx_stat st = {0};
    r = a[2].u.i ? vfs_lstat(abs, &st) : vfs_stat(abs, &st);
    return r ? fs_err(r) : metadata_out(out, cap, &st);
}

static int f_fdmetadata(void *ctx, const rmi_value_t *a, int n, rmi_value_t *out, int cap) {
    (void)ctx;
    struct process *p = rmi_caller();
    if (!p) return RMI_ERR_PERM;
    if (cap < 1 || n != 1 || a[0].type != RMI_INT || a[0].u.i < 0 ||
            a[0].u.i > INT32_MAX) return RMI_ERR_INVAL;
    struct ufile *file = fd_get(p, (int)a[0].u.i);
    if (!file) return RMI_ERR_NOENT;
    struct lx_stat st = {0};
    int r = file->ops->stat ? file->ops->stat(file, &st) : -LX_EINVAL;
    ufile_put(file);
    return r ? fs_err(r) : metadata_out(out, cap, &st);
}

static int f_dirpage(void *ctx, const rmi_value_t *a, int n, rmi_value_t *out, int cap) {
    (void)ctx;
    struct process *p = rmi_caller();
    if (!p) return RMI_ERR_PERM;
    if (cap < 1 || n != 1 || a[0].type != RMI_INT || a[0].u.i < 0 ||
            a[0].u.i > INT32_MAX) return RMI_ERR_INVAL;
    struct ufile *f = fd_get(p, (int)a[0].u.i);
    if (!f) return RMI_ERR_NOENT;
    enum { PAGE_CAP = 4096 };
    int result = RMI_ERR_INVAL;
    if ((f->mode & LX_S_IFMT) == LX_S_IFDIR && f->ops->getdents) {
        uint8_t *buf = kmalloc(PAGE_CAP);
        if (!buf) result = RMI_ERR_NOMEM;
        else {
            memset(buf, 0, PAGE_CAP);
            /* The directory operation locks the cursor for the entire page. */
            int64_t got = f->ops->getdents(f, buf, PAGE_CAP);
            result = got < 0 ? fs_err((int)got) : got > PAGE_CAP ? RMI_ERR_IO :
                ret_bytes(out, cap, buf, (uint32_t)got);
            kfree(buf);
        }
    }
    ufile_put(f);
    return result;
}

/* These calls do not expose a syscall dispatcher. All paths are resolved
 * against the caller's own directory descriptor, and buffers stay in RMI. */
static int fs_path_at(const rmi_value_t *a, char *abs) {
    if (!rmi_caller()) return RMI_ERR_PERM;
    if (a[0].type!=RMI_INT || (a[0].u.i!=LX_AT_FDCWD &&
        (a[0].u.i<0 || a[0].u.i>INT32_MAX)) || a[1].type!=RMI_STR ||
        !a[1].u.s || !*a[1].u.s || strlen(a[1].u.s)>=PROC_PATH_MAX) return RMI_ERR_INVAL;
    int r=vfs_abs_path(rmi_caller(),(int)a[0].u.i,a[1].u.s,abs,PROC_PATH_MAX);
    return r?fs_err(r):RMI_OK;
}
static int f_open_at(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap) {
    (void)ctx;
    const unsigned allowed=LX_O_ACCMODE|LX_O_CREAT|LX_O_EXCL|LX_O_TRUNC|LX_O_APPEND|
        LX_O_NONBLOCK|LX_O_DIRECTORY|LX_O_NOFOLLOW|LX_O_CLOEXEC;
    if(n!=4 || cap<1 || a[2].type!=RMI_INT || a[2].u.i<0 || (a[2].u.i&~(uint64_t)allowed) ||
       (a[2].u.i&LX_O_ACCMODE)==3 || a[3].type!=RMI_INT ||
       a[3].u.i<0 || a[3].u.i>07777)return RMI_ERR_INVAL;
    char path[PROC_PATH_MAX];int r=fs_path_at(a,path);if(r)return r;
    struct ufile *f=NULL;uint32_t flags=(uint32_t)a[2].u.i;
    r=vfs_open(path,flags&~LX_O_CLOEXEC,(uint32_t)a[3].u.i,&f);if(r)return fs_err(r);
    int fd=fd_install(rmi_caller(),f,3,(flags&LX_O_CLOEXEC)!=0);
    if(fd<0){ufile_put(f);return RMI_ERR_NOSPACE;}
    return ret_int(out,cap,fd);
}
static int f_unlink_at(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap) {
    (void)ctx;
    if(n!=3 || cap<1 || a[2].type!=RMI_INT || (a[2].u.i!=0 && a[2].u.i!=1))return RMI_ERR_INVAL;
    char path[PROC_PATH_MAX];int r=fs_path_at(a,path);if(r)return r;
    r=vfs_unlink(path,a[2].u.i!=0);
    return r?fs_err(r):ret_int(out,cap,0);
}
static int f_readlink_at(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap){
    (void)ctx;
    if(n!=2 || cap<1)return RMI_ERR_INVAL;
    char path[PROC_PATH_MAX],target[PROC_PATH_MAX];int r=fs_path_at(a,path);if(r)return r;
    long len=vfs_readlink(path,target,sizeof(target));
    return len<0?fs_err((int)len):len>(long)sizeof(target)?RMI_ERR_IO:ret_bytes(out,cap,target,(uint32_t)len);
}
static struct ufile *fs_caller_file(const rmi_value_t *a) {
    if(!rmi_caller() || a[0].type!=RMI_INT || a[0].u.i<0 || a[0].u.i>INT32_MAX)return NULL;
    return fd_get(rmi_caller(),(int)a[0].u.i);
}
static int f_sync(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap) {
    (void)ctx;
    if(n!=1 || cap<1)return RMI_ERR_INVAL;
    struct ufile *f=fs_caller_file(a);if(!f)return RMI_ERR_NOENT;
    int r=vfs_sync_file(f);ufile_put(f);
    return r?fs_err(r):ret_int(out,cap,0);
}
static int f_at_io(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap) {
    bool write=ctx!=NULL;
    if(n!=3 || cap<1 || a[1].type!=RMI_INT || a[1].u.i<0 ||
       (write?(a[2].type!=RMI_BYTES || a[2].u.b.len>RMI_FS_MAX_READ ||
               (a[2].u.b.len && !a[2].u.b.data)):
              (a[2].type!=RMI_INT || a[2].u.i<0 || a[2].u.i>RMI_FS_MAX_READ)))return RMI_ERR_INVAL;
    unsigned len=write?a[2].u.b.len:(unsigned)a[2].u.i;
    if((uint64_t)a[1].u.i>(uint64_t)INT64_MAX-len)return RMI_ERR_INVAL;
    struct ufile *f=fs_caller_file(a);if(!f)return RMI_ERR_NOENT;
    int result=RMI_ERR_INVAL;
    if(write && f->ops->pwrite && (f->flags&LX_O_ACCMODE)!=LX_O_RDONLY) {
        long put=f->ops->pwrite(f,a[2].u.b.data,len,a[1].u.i);
        result=put<0?fs_err((int)put):put>len?RMI_ERR_IO:ret_int(out,cap,put);
    } else if(!write && f->ops->pread && (f->flags&LX_O_ACCMODE)!=LX_O_WRONLY) {
        uint8_t *buf=kmalloc(len?len:1);
        if(!buf)result=RMI_ERR_NOMEM;
        else{
            long got=f->ops->pread(f,buf,len,a[1].u.i);
            result=got<0?fs_err((int)got):got>len?RMI_ERR_IO:ret_bytes(out,cap,buf,(uint32_t)got);
            kfree(buf);
        }
    }
    ufile_put(f);return result;
}
/* Readiness and byte-count operations stay in the caller's fd table. */
static int f_poll_fd(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap){
    (void)ctx;struct process *p=rmi_caller();if(!p)return RMI_ERR_PERM;
    if(n!=2||cap<1||a[0].type!=RMI_INT||a[0].u.i<0||a[0].u.i>INT32_MAX||a[1].type!=RMI_INT||a[1].u.i<0||a[1].u.i>0xffff)return RMI_ERR_INVAL;
    struct ufile *f=fd_get(p,(int)a[0].u.i);if(!f)return ret_int(out,cap,LX_POLLNVAL);
    int m=f->ops->poll?f->ops->poll(f):(LX_POLLIN|LX_POLLOUT);ufile_put(f);
    if(m<0)return fs_err(m);
    return ret_int(out,cap,m&((int)a[1].u.i|LX_POLLERR|LX_POLLHUP|LX_POLLNVAL));
}
static int f_available(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap){
    (void)ctx;struct process *p=rmi_caller();if(!p)return RMI_ERR_PERM;
    if(n!=1||cap<1||a[0].type!=RMI_INT||a[0].u.i<0||a[0].u.i>INT32_MAX)return RMI_ERR_INVAL;
    struct ufile *f=fd_get(p,(int)a[0].u.i);if(!f)return RMI_ERR_NOENT;
    int64_t bytes=vfs_read_available(f);ufile_put(f);
    if(bytes==-LX_ENOTTY)return RMI_ERR_NOIMPL;
    return bytes<0?fs_err((int)bytes):ret_int(out,cap,bytes);
}
/* Only descriptor flags, supported status flags and duplicates are exposed.
 * Do not pass commands or unrelated syscalls through to a Linux dispatcher. */
static int f_fd_control(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap) {
    (void)ctx;
    struct process *p=rmi_caller();if(!p)return RMI_ERR_PERM;
    if(n!=3 || cap<1 || a[0].type!=RMI_INT || a[0].u.i<0 || a[0].u.i>=PROC_MAX_FDS ||
       a[1].type!=RMI_INT || a[2].type!=RMI_INT || a[2].u.i<0 || a[2].u.i>INT32_MAX)
        return RMI_ERR_INVAL;
    int fd=(int)a[0].u.i,arg=(int)a[2].u.i;int64_t cmd=a[1].u.i;
    if(cmd==LX_F_GETFD || cmd==LX_F_SETFD) {
        if(cmd==LX_F_SETFD && (arg&~LX_FD_CLOEXEC))return RMI_ERR_INVAL;
        uint64_t flags=spin_lock_irqsave(&p->fd_lock);
        bool valid=p->fds[fd] && p->fds[fd]!=&vfs_reserved_fd;
        int result=0;
        if(valid){
            if(cmd==LX_F_SETFD)p->fd_cloexec[fd]=!!(arg&LX_FD_CLOEXEC);
            else result=p->fd_cloexec[fd]?LX_FD_CLOEXEC:0;
        }
        spin_unlock_irqrestore(&p->fd_lock,flags);
        return valid?ret_int(out,cap,result):RMI_ERR_NOENT;
    }
    struct ufile *file=fd_get(p,fd);if(!file)return RMI_ERR_NOENT;
    int value=0,err=0;
    if(cmd==LX_F_GETFL || cmd==LX_F_SETFL){
        kmutex_lock(&file->lock);
        uint32_t change=LX_O_NONBLOCK|LX_O_APPEND;
        uint32_t existing=file->flags;
        /* Creation-time flags do not belong in F_GETFL. */
        const uint32_t hidden=LX_O_CREAT|LX_O_EXCL|LX_O_TRUNC|LX_O_CLOEXEC;
        if(cmd==LX_F_GETFL)value=(int)(existing&~hidden);
        else if((uint32_t)arg&~(change|(existing&~hidden)))err=RMI_ERR_NOIMPL;
        else file->flags=(existing&~change)|((uint32_t)arg&change);
        kmutex_unlock(&file->lock);
    }else if(cmd==LX_F_DUPFD || cmd==LX_F_DUPFD_CLOEXEC){
        if(arg>=PROC_MAX_FDS)err=RMI_ERR_INVAL;
        else{
            struct ufile *dup=ufile_get(file);
            value=fd_install(p,dup,arg,cmd==LX_F_DUPFD_CLOEXEC);
            if(value<0){ufile_put(dup);err=RMI_ERR_NOSPACE;}
        }
    }else err=RMI_ERR_NOIMPL;
    ufile_put(file);return err?err:ret_int(out,cap,value);
}

/* A standard tmpfile has no visible directory entry and is released on
 * process exit even if userspace does not call fclose(). */
static int f_temporary(void *ctx,const rmi_value_t *a,int n,rmi_value_t *out,int cap) {
    (void)ctx;(void)a;
    struct process *p=rmi_caller();if(!p)return RMI_ERR_PERM;
    if(n || cap<1)return RMI_ERR_INVAL;
    struct ufile *file=NULL;
    int r=vfs_memfd("tmpfile",&file);if(r)return fs_err(r);
    int fd=fd_install(p,file,3,true);if(fd<0){ufile_put(file);return RMI_ERR_NOSPACE;}
    return ret_int(out,cap,fd);
}
static const struct rmi_sym_def fs_syms[] = {
    RMI_FUNC_DEF("temporary",RMI_ACCESS_PUBLIC_RW,f_temporary,NULL,"() -> int"),
    RMI_FUNC_DEF("fd_control",RMI_ACCESS_PUBLIC_RW,f_fd_control,NULL,"(fd:int, cmd:int, arg:int) -> int"),
    RMI_FUNC_DEF("poll_fd",RMI_ACCESS_PUBLIC_READ,f_poll_fd,NULL,"(fd:int, events:int) -> int"),
    RMI_FUNC_DEF("available",RMI_ACCESS_PUBLIC_READ,f_available,NULL,"(fd:int) -> int"),
    RMI_FUNC_DEF("open_at", RMI_ACCESS_PUBLIC_RW, f_open_at, NULL, "(dirfd:int, path:str, flags:int, mode:int) -> int"),
    RMI_FUNC_DEF("unlink_at", RMI_ACCESS_PUBLIC_RW, f_unlink_at, NULL, "(dirfd:int, path:str, directory:int) -> int"),
    RMI_FUNC_DEF("readlink_at", RMI_ACCESS_PUBLIC_READ, f_readlink_at, NULL, "(dirfd:int, path:str) -> bytes"),
    RMI_FUNC_DEF("read_at", RMI_ACCESS_PUBLIC_READ, f_at_io, NULL, "(fd:int, offset:int, size:int) -> bytes"),
    RMI_FUNC_DEF("write_at", RMI_ACCESS_PUBLIC_RW, f_at_io, (void*)1, "(fd:int, offset:int, data:bytes) -> int"),
    RMI_FUNC_DEF("sync_file", RMI_ACCESS_PUBLIC_RW, f_sync, NULL, "(fd:int) -> int"),
    RMI_FUNC_DEF("metadata_at", RMI_ACCESS_PUBLIC_READ, f_metadata, NULL, "(dirfd:int, path:str, nofollow:int) -> bytes"),
    RMI_FUNC_DEF("metadata_fd", RMI_ACCESS_PUBLIC_READ, f_fdmetadata, NULL, "(fd:int) -> bytes"),
    RMI_FUNC_DEF("dir_page", RMI_ACCESS_PUBLIC_READ, f_dirpage, NULL, "(fd:int) -> bytes"),
    RMI_FUNC_DEF("open", RMI_ACCESS_PUBLIC_RW, f_open, NULL, "(path:str, flags:int, mode:int) -> int"),
    RMI_FUNC_DEF("close", RMI_ACCESS_PUBLIC_RW, f_close, NULL, "(fd:int) -> int"),
    RMI_FUNC_DEF("read", RMI_ACCESS_PUBLIC_RW, f_read, NULL, "(fd:int, len:int) -> bytes"),
    RMI_FUNC_DEF("write", RMI_ACCESS_PUBLIC_RW, f_write, NULL, "(fd:int, data:bytes) -> int"),
    RMI_FUNC_DEF("lseek", RMI_ACCESS_PUBLIC_RW, f_lseek, NULL, "(fd:int, off:int, whence:int) -> int"),
    RMI_FUNC_DEF("stat", RMI_ACCESS_PUBLIC_READ, f_stat, NULL, "(path:str) -> str"),
    RMI_FUNC_DEF("list", RMI_ACCESS_PUBLIC_READ, f_list, NULL, "(path:str) -> str"),
    RMI_FUNC_DEF("unlink", RMI_ACCESS_PUBLIC_RW, f_unlink, NULL, "(path:str) -> int"),
    RMI_FUNC_DEF("rmdir", RMI_ACCESS_PUBLIC_RW, f_rmdir, NULL, "(path:str) -> int"),
    RMI_FUNC_DEF("mkdir", RMI_ACCESS_PUBLIC_RW, f_mkdir, NULL, "(path:str) -> int"),
    RMI_FUNC_DEF("rename", RMI_ACCESS_PUBLIC_RW, f_rename, NULL, "(from:str, to:str) -> int"),
    RMI_FUNC_DEF("truncate", RMI_ACCESS_PUBLIC_RW, f_truncate, NULL, "(path:str, size:int) -> int"),
    RMI_FUNC_DEF("ftruncate", RMI_ACCESS_PUBLIC_RW, f_ftruncate, NULL, "(fd:int, size:int) -> int"),
    RMI_FUNC_DEF("getcwd", RMI_ACCESS_PUBLIC_READ, f_getcwd, NULL, "() -> str"),
    RMI_FUNC_DEF("chdir", RMI_ACCESS_PUBLIC_RW, f_chdir, NULL, "(path:str) -> int"),
    RMI_FUNC_DEF("try_lock", RMI_ACCESS_PUBLIC_RW, f_file_lock, (void *)FILE_LOCK_TRY, "(fd:int) -> int"),
    RMI_FUNC_DEF("unlock", RMI_ACCESS_PUBLIC_RW, f_file_lock, (void *)FILE_LOCK_DROP, "(fd:int) -> int"),
    RMI_FUNC_DEF("lock_held", RMI_ACCESS_PUBLIC_READ, f_file_lock, (void *)FILE_LOCK_QUERY, "(fd:int) -> int"),
    RMI_FUNC_DEF("open_flags", RMI_ACCESS_PUBLIC_READ, f_open_flags, NULL, "(fd:int) -> int"),
    RMI_FUNC_DEF("dup_to", RMI_ACCESS_PUBLIC_RW, f_dup_to, NULL, "(src:int, dst:int) -> int"),
    RMI_FUNC_DEF("mounts", RMI_ACCESS_PUBLIC_READ, f_mounts, NULL, "() -> str"),
    RMI_FUNC_DEF("mount", RMI_ACCESS_PRIVATE, f_mount, NULL, "(device:str, point:str) -> int"),
    RMI_FUNC_DEF("umount", RMI_ACCESS_PRIVATE, f_umount, NULL, "(point:str) -> int"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(fs, "files, directories and mounts", RMI_ACCESS_PUBLIC_READ, fs_syms);
