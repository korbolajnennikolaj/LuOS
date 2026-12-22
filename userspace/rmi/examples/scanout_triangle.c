// SPDX-License-Identifier: MIT
#include <rmi.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

struct vertex { int16_t x, y; uint8_t r, g, b, a; };
_Static_assert(sizeof(struct vertex) == 8, "v1 vertex size");
static rmi_value_t num(int64_t v) { return (rmi_value_t){.type=RMI_INT,.u.i=v}; }
static int index_of(const char *s) {
    int v = 0;
    if (!*s) return -1;
    for (; *s; ++s) {
        if (*s < '0' || *s > '9' || v > 100) return -1;
        v = 10*v + (*s-'0');
    }
    return v;
}

int main(int argc, char **argv) {
    if (argc != 4 || strcmp(argv[1], "--fullscreen") || index_of(argv[2]) < 0 || index_of(argv[3]) < 0) {
        printf("usage: scanout_triangle --fullscreen DEVICE MONITOR\n"); return 2;
    }
    rmi_space_t gpu = rmi_import(RMI_NAMED, "gpu");
    rmi_value_t a[4] = {num(1),num(index_of(argv[2])),num(index_of(argv[3])),num(1)}, ret[4] = {0};
    int n = 0, rc = rmi_call(gpu,"scanout_open",a,4,ret,4,&n);
    if (rc || n != 4) { printf("scanout_open: %s (%d), no frame presented\n",rmi_strerror(rc),rc); return 1; }
    int64_t h = ret[0].u.i;
    printf("%dx%d: %s\n",(int)ret[2].u.i,(int)ret[3].u.i,
           ret[1].u.i == 1 ? "direct render-to-scanout" : "GPU blit to scanout");
    a[0] = num(h);
    a[1] = num(0x102040);
    struct vertex v[] = {{-22000,-18000,255,40,20,255},{22000,-18000,30,255,50,255},{0,23000,25,70,255,255}};
    a[2] = (rmi_value_t){.type=RMI_BYTES,.u.b={.data=(uint8_t*)v,.len=sizeof(v)}};
    int frames = 0;
    for (; frames < 180; ++frames) {
        v[2].x = (int16_t)((frames % 90 - 45)*300);
        rc = rmi_call(gpu,"scanout_frame",a,3,ret,1,&n);
        if (rc || n != 1) break;
    }
    printf("completed flips: %d/180, frame status %d\n",frames,rc);
    rc = rmi_call(gpu,"scanout_close",a,1,ret,1,&n);
    if (rc) printf("close: %s (%d)\n",rmi_strerror(rc),rc);
    return frames == 180 && !rc ? 0 : 1;
}
