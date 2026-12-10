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

static int f_rename(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    const char *from = arg_str(a, n, 0, NULL);
    const char *to = arg_str(a, n, 1, NULL);
    if (!from || !to) return RMI_ERR_INVAL;
    char a1[PROC_PATH_MAX], a2[PROC_PATH_MAX];
    int r = abs_path(from, a1, sizeof(a1));
    if (r) return r;
    r = abs_path(to, a2, sizeof(a2));
    if (r) return r;
    int vr = vfs_rename(a1, a2);
    if (vr) return fs_err(vr);
    return ret_int(ret, cap, 0);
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
    const char *cwd = p ? p->cwd : rootfs_cwd();
    return ret_str(ret, cap, cwd && cwd[0] ? cwd : "/");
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
    strncpy(p->cwd, abs, sizeof(p->cwd) - 1);
    p->cwd[sizeof(p->cwd) - 1] = '\0';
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

static const struct rmi_sym_def fs_syms[] = {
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
    RMI_FUNC_DEF("mounts", RMI_ACCESS_PUBLIC_READ, f_mounts, NULL, "() -> str"),
    RMI_FUNC_DEF("mount", RMI_ACCESS_PRIVATE, f_mount, NULL, "(device:str, point:str) -> int"),
    RMI_FUNC_DEF("umount", RMI_ACCESS_PRIVATE, f_umount, NULL, "(point:str) -> int"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(fs, "files, directories and mounts", RMI_ACCESS_PUBLIC_READ, fs_syms);
