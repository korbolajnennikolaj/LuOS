/* SPDX-License-Identifier: MIT */
/* Real ring-3 route query, independent of hardware renderer capability. */
#include <rmi/media_route.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define CHECK(x) do { if (!(x)) { printf("GPU_ROUTE FAIL line %d rc=%d\n", __LINE__, rc); return 1; } } while (0)

static int query(rmi_space_t gpu, int monitor, rmi_render_route_t *out) {
    int rc = RMI_ERR_BUSY;
    for (unsigned i = 0; i < 50 && rc == RMI_ERR_BUSY; ++i) {
        rc = rmi_render_route_query(gpu, monitor, out);
        if (rc == RMI_ERR_BUSY) sleep_ms(2);
    }
    return rc;
}

int main(int argc, char **argv) {
    int rc = 0;
    if (argc != 2 || (strcmp(argv[1], "software") && strcmp(argv[1], "hardware"))) {
        printf("usage: gpu_route_test software|hardware\n");
        return 2;
    }
    int software = !strcmp(argv[1], "software");
    rmi_space_t gpu = rmi_import(RMI_NAMED, "gpu");
    CHECK(gpu);
    rmi_render_route_t route, again;
    rc = query(gpu, -1, &route);
    CHECK(rc == RMI_OK);
    CHECK(software ? route.device == -1 && route.monitor == -1 : route.device >= 0 && route.monitor >= 0);
    rc = query(gpu, route.monitor, &again);
    CHECK(rc == RMI_OK && again.device == route.device && again.monitor == route.monitor && again.generation == route.generation);
    if (!software) {
        /* Older applications use this two-result route entry point. */
        rmi_value_t a = rmi_media_int(route.monitor), v[2] = {{0}};
        int n = 0;
        rc = RMI_ERR_BUSY;
        for (unsigned i = 0; i < 50 && rc == RMI_ERR_BUSY; ++i) {
            rc = rmi_call(gpu, "scanout_rgba_target", &a, 1, v, 2, &n);
            if (rc == RMI_ERR_BUSY) sleep_ms(2);
        }
        CHECK(rc == RMI_OK && n == 2 && v[0].type == RMI_INT && v[1].type == RMI_INT &&
              v[0].u.i == route.device && v[1].u.i == route.monitor);
    }
    printf("GPU_ROUTE PASS %s dev=%d mon=%d gen=%u\n", argv[1], route.device, route.monitor, route.generation);
    return 0;
}
