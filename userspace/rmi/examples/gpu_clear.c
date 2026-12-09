// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include <rmi.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void put_u8(uint8_t *p, uint32_t *n, uint8_t v) { p[(*n)++] = v; }
static void put_u32(uint8_t *p, uint32_t *n, uint32_t v) { memcpy(p + *n, &v, 4); *n += 4; }
static void put_u64(uint8_t *p, uint32_t *n, uint64_t v) { memcpy(p + *n, &v, 8); *n += 8; }
static void put_f32(uint8_t *p, uint32_t *n, float v) { uint32_t u; memcpy(&u, &v, 4); put_u32(p, n, u); }

static int call_gl(rmi_space_t gpu, int client, const char *name, const uint8_t *args, uint32_t len) {
    rmi_value_t a[3], ret[1];
    int nret = 0;
    memset(a, 0, sizeof(a));
    a[0].type = RMI_INT;
    a[0].u.i = client;
    a[1].type = RMI_STR;
    a[1].u.s = name;
    a[2].type = RMI_BYTES;
    a[2].u.b.data = args;
    a[2].u.b.len = len;
    int r = rmi_call(gpu, "call_opengl_func", a, 3, ret, 1, &nret);
    if (r == RMI_OK && nret > 0) rmi_value_free(&ret[0]);
    return r;
}

int main(void) {
    rmi_space_t gpu = rmi_import(RMI_NAMED, "gpu");
    if (!gpu) {
        printf("gpu space not found\n");
        return 1;
    }

    rmi_value_t a[2], ret[1];
    int nret = 0;
    memset(a, 0, sizeof(a));
    a[0].type = RMI_INT;
    a[0].u.i = 0;
    a[1].type = RMI_INT;
    a[1].u.i = 1;
    int r = rmi_call(gpu, "client_open", a, 2, ret, 1, &nret);
    if (r != RMI_OK || nret < 1) {
        printf("client_open failed: %s\n", rmi_strerror(r));
        return 1;
    }
    int client = (int)ret[0].u.i;

    uint8_t args[64];
    uint32_t n = 0;
    put_u8(args, &n, 1); put_f32(args, &n, 0.2f);
    put_u8(args, &n, 1); put_f32(args, &n, 0.4f);
    put_u8(args, &n, 1); put_f32(args, &n, 0.6f);
    put_u8(args, &n, 1); put_f32(args, &n, 1.0f);
    call_gl(gpu, client, "glClearColor", args, n);

    n = 0;
    put_u8(args, &n, 0); put_u64(args, &n, 0x4000);
    call_gl(gpu, client, "glClear", args, n);

    call_gl(gpu, client, "glFlush", NULL, 0);

    memset(a, 0, sizeof(a));
    a[0].type = RMI_INT;
    a[0].u.i = client;
    rmi_call(gpu, "client_close", a, 1, ret, 1, &nret);
    printf("gpu clear submitted\n");
    return 0;
}
