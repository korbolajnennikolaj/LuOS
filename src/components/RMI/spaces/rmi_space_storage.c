// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/Memory/heap.h"
#include "drivers/Storage/block_device.h"

#include <stdio.h>
#include <string.h>

#define RMI_STORAGE_MAX_SECTORS 127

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

static int64_t arg_int(const rmi_value_t *a, int n, int i, int64_t def) {
    if (!a || i >= n || i < 0) return def;
    if (a[i].type == RMI_INT || a[i].type == RMI_BOOL) return a[i].u.i;
    if (a[i].type == RMI_FLOAT) return (int64_t)a[i].u.f;
    return def;
}

static struct block_device *dev_at(int64_t index) {
    if (index < 0 || index >= (int64_t)get_device_count()) return NULL;
    return block_device_get((uint32_t)index);
}

static int sget_count(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, (int64_t)get_device_count());
}

static int sfn_devices(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    char buf[4096];
    size_t o = 0;
    buf[0] = '\0';
    uint32_t count = get_device_count();
    for (uint32_t i = 0; i < count && o + 160 < sizeof(buf); i++) {
        struct block_device *d = block_device_get(i);
        if (!d) continue;
        int w = snprintf(buf + o, sizeof(buf) - o, "%u %s %llu %u\n", i, d->name,
                         (unsigned long long)d->sector_count, d->sector_size);
        if (w > 0) o += (size_t)w;
    }
    return ret_str(ret, cap, buf);
}

static int sfn_info(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct block_device *d = dev_at(arg_int(a, n, 0, -1));
    if (!d) return RMI_ERR_NOENT;
    char line[160];
    snprintf(line, sizeof(line), "index=%lld name=%s sectors=%llu sector_size=%u bytes=%llu writable=%d",
             (long long)arg_int(a, n, 0, 0), d->name, (unsigned long long)d->sector_count, d->sector_size,
             (unsigned long long)(d->sector_count * d->sector_size),
             (d->write_sectors || d->raw_write_sectors) ? 1 : 0);
    return ret_str(ret, cap, line);
}

static int sfn_read(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct block_device *d = dev_at(arg_int(a, n, 0, -1));
    if (!d) return RMI_ERR_NOENT;
    uint64_t lba = (uint64_t)arg_int(a, n, 1, 0);
    uint32_t count = (uint32_t)arg_int(a, n, 2, 1);
    if (!count || count > RMI_STORAGE_MAX_SECTORS) return RMI_ERR_INVAL;
    if (!d->sector_size || lba >= d->sector_count || count > d->sector_count - lba) return RMI_ERR_INVAL;
    /* sector_size comes from the device (possibly a USB bridge).  Reject
     * absurd values and do the byte count in 64 bits so count*sector_size
     * cannot wrap into a small kmalloc. */
    if (d->sector_size < 512 || d->sector_size > 4096 ||
        (d->sector_size & (d->sector_size - 1)) != 0) return RMI_ERR_IO;
    uint64_t bytes64 = (uint64_t)count * (uint64_t)d->sector_size;
    if (bytes64 > 65024u) return RMI_ERR_TOOBIG;
    uint32_t bytes = (uint32_t)bytes64;
    uint8_t *buf = kmalloc(bytes);
    if (!buf) return RMI_ERR_NOMEM;
    int r = block_cache_read(d, lba, count, buf);
    if (r) {
        kfree(buf);
        return RMI_ERR_IO;
    }
    int rr = ret_bytes(ret, cap, buf, bytes);
    kfree(buf);
    return rr;
}

static int sfn_write(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct block_device *d = dev_at(arg_int(a, n, 0, -1));
    if (!d) return RMI_ERR_NOENT;
    uint64_t lba = (uint64_t)arg_int(a, n, 1, 0);
    if (n < 3 || a[2].type != RMI_BYTES || !d->sector_size) return RMI_ERR_INVAL;
    uint32_t len = a[2].u.b.len;
    if (!len || len % d->sector_size) return RMI_ERR_INVAL;
    uint32_t count = len / d->sector_size;
    if (count > RMI_STORAGE_MAX_SECTORS || lba >= d->sector_count || count > d->sector_count - lba)
        return RMI_ERR_INVAL;
    int r = block_cache_write(d, lba, count, (void *)a[2].u.b.data);
    if (r) return RMI_ERR_IO;
    return ret_int(ret, cap, (int64_t)count);
}

static int sfn_flush(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    struct block_device *d = dev_at(arg_int(a, n, 0, -1));
    if (!d) return RMI_ERR_NOENT;
    int r = block_cache_flush(d);
    if (r) return RMI_ERR_IO;
    return ret_int(ret, cap, 0);
}

static const struct rmi_sym_def storage_syms[] = {
    RMI_VAR_GETTER("count", RMI_INT, RMI_ACCESS_PUBLIC_READ, sget_count, NULL),
    RMI_FUNC_DEF("devices", RMI_ACCESS_PUBLIC_READ, sfn_devices, NULL, "() -> str"),
    RMI_FUNC_DEF("info", RMI_ACCESS_PUBLIC_READ, sfn_info, NULL, "(index:int) -> str"),
    RMI_FUNC_DEF("read", RMI_ACCESS_PRIVATE, sfn_read, NULL, "(index:int, lba:int, count:int) -> bytes"),
    RMI_FUNC_DEF("write", RMI_ACCESS_PRIVATE, sfn_write, NULL, "(index:int, lba:int, data:bytes) -> int"),
    RMI_FUNC_DEF("flush", RMI_ACCESS_PUBLIC_RW, sfn_flush, NULL, "(index:int) -> int"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(storage, "block devices and partitions", RMI_ACCESS_PUBLIC_READ, storage_syms);
