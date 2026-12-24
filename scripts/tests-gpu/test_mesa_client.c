/* SPDX-License-Identifier: MIT */
/* White-box regression test for the actual kernel GPU client/ring code.
 * Device enumeration, Mesa process, IRQ and scheduler/hardware I/O are the
 * test boundaries; client selection, ownership, ring and epoch are real. */
#include <assert.h>
#include <stdio.h>
#include "host_irq.h"
#include "drivers/GPU/gpu_core.c"

static int starts, pins, unpins, async_starts, flushes;
static int host_device = GPU_SOFTWARE_DEVICE;
static uint32_t host_epoch = 37;
static int start_result;
static bool ready = true, pin_allowed = true;
static unsigned pinned;

int mesa_start(void) { ++starts; return start_result; }
bool mesa_pin_host(uint32_t *epoch) {
    ++pins;
    if (!pin_allowed) return false;
    ++pinned;
    *epoch = host_epoch;
    return true;
}
void mesa_unpin_host(void) { assert(pinned); --pinned; ++unpins; }
int mesa_host_device(void) { assert(pinned); return host_device; }
bool mesa_ready(void) { return ready; }
bool mesa_failed(void) { return false; }
uint32_t mesa_epoch_get(void) { return host_epoch; }
bool mesa_host_pid_get(void) { return true; }
int mesa_start_async(void) { ++async_starts; return GPU_OK; }
void mesa_on_flush(int dev, struct gpu_ring_slot *slot) {
    assert(pinned);
    assert(dev == host_device && slot->device == (uint32_t)dev);
    ++flushes;
}

/* The tested path issues no hardware commands. Refuse unexpected calls. */
void logger_printf(enum logger_level_t level, const char *caller, const char *format, ...) {
    (void)level; (void)caller; (void)format;
}
void *get_self_driver(enum DRIVER_TYPE type, int sub_type) { (void)type; (void)sub_type; return NULL; }
void scheduler_wake_all(void *channel) { (void)channel; }
uint64_t scheduler_ticks(void) { return 0; }
struct task *current_task(void) { return NULL; }
int scheduler_wait(void *channel, volatile int *flag, uint64_t ms) {
    (void)channel; (void)flag; (void)ms; assert(!"unexpected scheduler wait"); return -1;
}
int lkpi_gpu_open_dev(unsigned int devt, unsigned int flags, void **handle) {
    (void)devt; (void)flags; (void)handle; assert(!"unexpected DRM open"); return -1;
}
void lkpi_gpu_close_dev(void *handle) { (void)handle; assert(!"unexpected DRM close"); }
long lkpi_gpu_ioctl(void *handle, unsigned int cmd, void *arg) {
    (void)handle; (void)cmd; (void)arg; assert(!"unexpected DRM ioctl"); return -1;
}
void lkpi_file_get(void *handle) { (void)handle; assert(!"unexpected file get"); }
void lkpi_file_put(void *handle) { (void)handle; assert(!"unexpected file put"); }
long lkpi_gpu_drm_version(void *handle, int *major, int *minor, int *patch,
                          char *name, int name_cap, char *date, int date_cap,
                          char *desc, int desc_cap) {
    (void)handle; (void)major; (void)minor; (void)patch; (void)name; (void)name_cap;
    (void)date; (void)date_cap; (void)desc; (void)desc_cap;
    assert(!"unexpected DRM identity query"); return -1;
}

static void check_route(int id, int dev, unsigned api) {
    assert(id == GPU_MAX_CLIENTS);
    struct gpu_client *c = client_get(id);
    assert(c && c->owns_host_pin && c->tr_epoch == host_epoch);
    assert(c->dev_idx == dev && c->api == api);
    assert(gpu_cmd_begin(id) == GPU_OK);
    gpu_batch_hdr *hdr = (gpu_batch_hdr *)&c->batch[GPU_BATCH_HDR_OFF];
    assert(hdr->device == (uint32_t)dev && hdr->api == api);
    assert(gpu_cmd_abort(id) == GPU_OK);
}

int main(void) {
    const uint64_t clear_mask = 0x4000; /* GL_COLOR_BUFFER_BIT */
    /* simpledrm card0 exists, actual render device lives at nonzero index. */
    gpu_device_count = 3;
    gpu_devices[0].valid = 1;
    strcpy(gpu_devices[0].driver, "simpledrm");
    strcpy(gpu_devices[0].card, "card0");
    gpu_devices[2].valid = 1;
    strcpy(gpu_devices[2].card, "card2");
    strcpy(gpu_devices[2].driver, "test-render");

    /* Software never becomes raw/public/nonexclusive card0. */
    assert(gpu_client_open(GPU_SOFTWARE_DEVICE, GPU_API_OPENGL) == GPU_ERR_NODEV);
    assert(gpu_mesa_client_open(-1, GPU_API_NONE) == GPU_ERR_PARAM);
    assert(gpu_mesa_client_open(-2, GPU_API_OPENGL) == GPU_ERR_NODEV);
    assert(gpu_mesa_client_open(GPU_SOFTWARE_DEVICE, GPU_API_OPENGL) == GPU_ERR_NODEV);
    assert(starts == 0 && pins == 0);
    assert(gpu_mesa_client_open(0, GPU_API_OPENGL) == GPU_ERR_NODEV);
    assert(pins == 1 && unpins == 1 && pinned == 0);

    int id = gpu_mesa_client_open(-1, GPU_API_OPENGL);
    check_route(id, GPU_SOFTWARE_DEVICE, GPU_API_OPENGL);
    assert(pinned == 1);
    assert(gpu_client_open(0, GPU_API_NONE) == GPU_ERR_BUSY);
    assert(gpu_mesa_client_open(-1, GPU_API_VULKAN) == GPU_ERR_BUSY);
    assert(pinned == 1 && unpins == 2);
    assert(gpu_cmd_begin(id) == GPU_OK);
    assert(gpu_cmd_gl(id, GPU_CMD_GL_CLEAR, 1, &clear_mask, NULL, 0, 0) == GPU_OK);
    assert(gpu_flush(id, 0) == GPU_OK);
    assert(flushes == 1 && gpu_software_ctx.total_flushed == 1);
    assert(gpu_ctx[0].total_flushed == 0);
    assert(gpu_client_close(id) == GPU_OK && pinned == 0);
    assert(gpu_client_close(id) == GPU_ERR_PARAM && pinned == 0);

    /* An explicit wrong card returns NODEV rather than another host. */
    host_device = 2;
    ++host_epoch;
    assert(gpu_mesa_client_open(0, GPU_API_VULKAN) == GPU_ERR_NODEV && pinned == 0);
    id = gpu_mesa_client_open(-1, GPU_API_VULKAN);
    check_route(id, 2, GPU_API_VULKAN);
    assert(gpu_cmd_begin(id) == GPU_OK);
    assert(gpu_cmd_vk(id, GPU_CMD_VK_ENUMERATE_INSTANCE_VERSION, 0, NULL, NULL, 0, 4) == GPU_OK);
    assert(gpu_flush(id, 0) == GPU_OK);
    assert(flushes == 2 && gpu_ctx[2].total_flushed == 1);
    assert(gpu_ctx[0].total_flushed == 0 && gpu_software_ctx.total_flushed == 1);
    assert(gpu_client_close(id) == GPU_OK && pinned == 0);
    id = gpu_mesa_client_open(2, GPU_API_OPENGL);
    check_route(id, 2, GPU_API_OPENGL);
    assert(gpu_cmd_begin(id) == GPU_OK);
    assert(gpu_cmd_gl(id, GPU_CMD_GL_CLEAR, 1, &clear_mask, NULL, 0, 0) == GPU_OK);
    ++host_epoch;   /* host restarted after the reservation */
    assert(gpu_flush(id, 0) == GPU_ERR_NO_TRANSLATOR);
    assert(flushes == 2 && gpu_ctx[2].total_flushed == 2);
    assert(gpu_ctx[2].ring[1].status == (uint32_t)GPU_ERR_NO_TRANSLATOR);
    assert(gpu_ctx[2].ring[1].done_flag && !gpu_ctx[2].ring[1].held);
    assert(gpu_client_close(id) == GPU_OK && pinned == 0);

    /* Raw client and probe state remain real ownership gates. */
    int raw = gpu_client_open(0, GPU_API_NONE);
    assert(raw >= 0 && raw < GPU_MAX_CLIENTS);
    assert(gpu_mesa_client_open(-1, GPU_API_OPENGL) == GPU_ERR_BUSY && pinned == 0);
    int prior = unpins;
    assert(gpu_client_close(raw) == GPU_OK && unpins == prior);
    gpu_probe_control = 1;
    assert(gpu_mesa_client_open(-1, GPU_API_OPENGL) == GPU_ERR_BUSY && pinned == 0);
    gpu_probe_control = 0;
    gpu_probe_live = 1;
    assert(gpu_mesa_client_open(-1, GPU_API_OPENGL) == GPU_ERR_BUSY && pinned == 0);
    gpu_probe_live = 0;

    /* Invalid host route and start/pin failures must not leak a pin. */
    host_device = 1;   /* hole in registry */
    assert(gpu_mesa_client_open(-1, GPU_API_OPENGL) == GPU_ERR_NODEV && pinned == 0);
    prior = unpins;
    start_result = GPU_ERR_NO_TRANSLATOR;
    int prev_pins = pins;
    assert(gpu_mesa_client_open(-1, GPU_API_OPENGL) == GPU_ERR_NO_TRANSLATOR);
    assert(pins == prev_pins && unpins == prior);
    start_result = GPU_OK;
    pin_allowed = false;
    assert(gpu_mesa_client_open(-1, GPU_API_OPENGL) == GPU_ERR_BUSY);
    ready = false;
    assert(gpu_mesa_client_open(-1, GPU_API_OPENGL) == GPU_ERR_NO_TRANSLATOR);
    assert(unpins == prior && pinned == 0);
    pin_allowed = ready = true;
    host_device = GPU_SOFTWARE_DEVICE;
    id = gpu_mesa_client_open(-1, GPU_API_VULKAN);
    check_route(id, GPU_SOFTWARE_DEVICE, GPU_API_VULKAN);
    assert(gpu_client_close(id) == GPU_OK && pinned == 0);
    assert(exclusive_client == -1 && async_starts == 0);
    assert(pins == unpins + 2); /* two failed pin attempts */
    puts("PASS Mesa client selection, exclusive ownership, epoch, failure/unpin");
    return 0;
}
