// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "ps2_mouse_driver.h"

#include "components/drivers.h"
#include "components/Interruptions/ioapic.h"
#include "components/Interruptions/isr.h"
#include "components/logger.h"
#include "drivers/Timer/timer.h"
#include "kernel/scheduler/spinlock.h"
#include "ps2_keyboard_driver.h"
#include "mouse_driver.h"

#include <ports.h>
#include <stddef.h>

static struct ps2_mouse_state mouse_state = {0};
static spinlock_t mouse_lock = SPINLOCK_INIT;
/* Set when no PS/2 controller answered at init (USB-only machine): the data
 * polls below would read 0xFF from every port forever. */
static volatile bool ps2_controller_absent = false;

#define PACKET_SIZE_STD 3
#define PACKET_SIZE_WHEEL 4

static uint8_t packet_buf[4];
static uint8_t packet_pos = 0;
static uint8_t packet_size = PACKET_SIZE_STD;

#define MOUSE_WRITE_TIMEOUT_MS 20
#define MOUSE_READ_TIMEOUT_MS 50
#define MOUSE_RESET_TIMEOUT_MS 750
#define MOUSE_NO_DATA 0x00

static uint64_t (*mouse_uptime_ms)(void) = NULL;

static uint64_t mouse_now_ms(void) {
    return mouse_uptime_ms ? mouse_uptime_ms() : 0;
}

static bool mouse_wait_status(uint8_t mask, bool want_set, uint32_t timeout_ms) {
    uint64_t t0 = mouse_now_ms();
    uint32_t spins = 0;
    for (;;) {
        bool set = (inb(PS2_STATUS_PORT) & mask) != 0;
        if (set == want_set) return true;
        if (mouse_uptime_ms) {
            if (mouse_now_ms() - t0 >= timeout_ms) return false;
        } else if (++spins > 100000u) {
            return false;
        }
        asm volatile("pause");
    }
}

static void mouse_wait_write(void) {
    mouse_wait_status(PS2_STATUS_INPUT_FULL, false, MOUSE_WRITE_TIMEOUT_MS);
}

static bool mouse_wait_read_ms(uint32_t timeout_ms) {
    return mouse_wait_status(PS2_STATUS_OUTPUT_FULL, true, timeout_ms);
}

static void mouse_wait_read(void) {
    mouse_wait_read_ms(MOUSE_READ_TIMEOUT_MS);
}

static uint8_t mouse_read_byte(uint32_t timeout_ms) {
    if (!mouse_wait_read_ms(timeout_ms)) return MOUSE_NO_DATA;
    return inb(PS2_DATA_PORT);
}

static uint8_t mouse_write(uint8_t cmd) {
    mouse_wait_write(); outb(PS2_COMMAND_PORT, PS2_CMD_WRITE_AUX);
    mouse_wait_write(); outb(PS2_DATA_PORT, cmd);
    return mouse_read_byte(MOUSE_READ_TIMEOUT_MS);
}

static bool mouse_detect_wheel(void) {
    mouse_write(MOUSE_CMD_SET_SAMPLE_RATE); mouse_write(200);
    mouse_write(MOUSE_CMD_SET_SAMPLE_RATE); mouse_write(100);
    mouse_write(MOUSE_CMD_SET_SAMPLE_RATE); mouse_write(80);
    mouse_write(MOUSE_CMD_GET_DEVICE_ID);
    return mouse_read_byte(MOUSE_READ_TIMEOUT_MS) == 3;
}

static void ps2_mouse_apply_packet(void) {
    uint8_t flags = packet_buf[0];

    uint64_t irq_flags = spin_lock_irqsave(&mouse_lock);

    mouse_state.btn_left = (flags & MOUSE_PACKET_BTN_LEFT) != 0;
    mouse_state.btn_right = (flags & MOUSE_PACKET_BTN_RIGHT) != 0;
    mouse_state.btn_middle = (flags & MOUSE_PACKET_BTN_MIDDLE) != 0;

    if ((flags & MOUSE_PACKET_X_OVERFLOW) || (flags & MOUSE_PACKET_Y_OVERFLOW)) {
        spin_unlock_irqrestore(&mouse_lock, irq_flags);
        return;
    }

    int32_t dx = (int8_t)packet_buf[1];
    int32_t dy = (int8_t)packet_buf[2];

    mouse_state.x += dx;
    mouse_state.y -= dy;

    if (mouse_state.has_wheel && packet_size == PACKET_SIZE_WHEEL) {
        int8_t dw = (int8_t)(packet_buf[3] & 0x0F);
        if (dw & 0x08) dw |= 0xF0;
        mouse_state.wheel += dw;
    }

    spin_unlock_irqrestore(&mouse_lock, irq_flags);
}

void ps2_mouse_handler(void) {
    if (ps2_controller_absent) return;

    uint64_t flags = ps2_bus_acquire();

    /* Bounded per poll: the next byte is read at the next interrupt or poll. */
    for (int n = 0; n < 256; n++) {
        uint8_t status = inb(PS2_STATUS_PORT);

        if (!(status & PS2_STATUS_OUTPUT_FULL)) break;
        if (!(status & PS2_STATUS_AUX_DATA)) break;

        uint8_t data = inb(PS2_DATA_PORT);

        if (packet_pos == 0 && !(data & MOUSE_PACKET_ALWAYS1)) continue;

        packet_buf[packet_pos++] = data;
        if (packet_pos < packet_size) continue;

        packet_pos = 0;
        ps2_mouse_apply_packet();
    }

    ps2_bus_release(flags);
}

static void ps2_mouse_irq_wrapper(struct registers *r) {
    (void)r;
    ps2_mouse_handler();
}

static void mouse_init(void) {
    struct tsc_driver *tsc = (struct tsc_driver *)get_self_driver(TIMER_DRIVER, TSC_TIMER);
    if (tsc && tsc->get_tsc_ticks_per_ms && tsc->get_tsc_ticks_per_ms())
        mouse_uptime_ms = tsc->get_tsc_uptime_ms;

    uint64_t bus_flags = ps2_bus_acquire();

    /* At most a bounded number of stale bytes is drained: without a PS/2
     * controller (a machine whose keyboard and mouse are USB only) the status
     * port reads 0xFF forever, and an unbounded loop here stopped the boot. */
    int drained = 0;
    uint8_t status = inb(PS2_STATUS_PORT);
    while ((status & PS2_STATUS_OUTPUT_FULL) && drained < 64) {
        inb(PS2_DATA_PORT);
        drained++;
        status = inb(PS2_STATUS_PORT);
    }
    if (status == 0xFF && inb(PS2_STATUS_PORT) == 0xFF) {
        ps2_controller_absent = true;
        ps2_bus_release(bus_flags);
        packet_size = PACKET_SIZE_STD;
        mouse_state.has_wheel = false;
        LOG_WARNING("no PS/2 controller answers on ports 0x60/0x64, the PS/2 mouse is left idle");
        return;
    }

    mouse_wait_write(); outb(PS2_COMMAND_PORT, PS2_CMD_ENABLE_AUX);
    mouse_wait_write(); outb(PS2_COMMAND_PORT, PS2_CMD_READ_CONFIG);
    mouse_wait_read(); uint8_t config = inb(PS2_DATA_PORT);

    config |= PS2_CONFIG_AUX_IRQ;
    config &= ~PS2_CONFIG_AUX_CLOCK;

    mouse_wait_write(); outb(PS2_COMMAND_PORT, PS2_CMD_WRITE_CONFIG);
    mouse_wait_write(); outb(PS2_DATA_PORT, config);

    uint8_t reset_ack = mouse_write(MOUSE_CMD_RESET);
    uint8_t self_test = mouse_read_byte(MOUSE_RESET_TIMEOUT_MS);
    uint8_t device_id = mouse_read_byte(MOUSE_READ_TIMEOUT_MS);

    if (reset_ack != 0xFA && self_test != 0xAA && reset_ack != 0xAA) {
        irq_register_handler(PS2_MOUSE_IRQ_VECTOR, ps2_mouse_irq_wrapper);
        ps2_bus_release(bus_flags);
        packet_size = PACKET_SIZE_STD;
        mouse_state.has_wheel = false;
        LOG_WARNING("no PS/2 mouse answered reset (ack=0x%02x self-test=0x%02x), aux port left idle",
                    (unsigned)reset_ack, (unsigned)self_test);
        return;
    }

    uint8_t defaults_ack = mouse_write(MOUSE_CMD_SET_DEFAULTS);

    if (mouse_detect_wheel()) {
        packet_size = PACKET_SIZE_WHEEL;
        mouse_state.has_wheel = true;
    } else {
        packet_size = PACKET_SIZE_STD;
        mouse_state.has_wheel = false;
    }

    uint8_t stream_ack = mouse_write(MOUSE_CMD_ENABLE_STREAM);
    irq_register_handler(PS2_MOUSE_IRQ_VECTOR, ps2_mouse_irq_wrapper);

    ps2_bus_release(bus_flags);

    LOG_DEBUG("reset ack=0x%02x self-test=0x%02x id=0x%02x, defaults ack=0x%02x, stream ack=0x%02x",
              (unsigned)reset_ack, (unsigned)self_test, (unsigned)device_id,
              (unsigned)defaults_ack, (unsigned)stream_ack);
    if (self_test != 0xAA)
        LOG_WARNING("PS/2 mouse self-test returned 0x%02x (expected 0xAA), mouse may be absent", (unsigned)self_test);
    LOG_INFO("PS/2 mouse ready, %s, %u-byte packets, IRQ12 on vector 0x%x",
             mouse_state.has_wheel ? "wheel detected" : "no wheel",
             (unsigned)packet_size, PS2_MOUSE_IRQ_VECTOR);
}

static struct ps2_mouse_state *mouse_get_state(void) {
    return &mouse_state;
}

static void mouse_reset_deltas(void) {
    uint64_t irq_flags = spin_lock_irqsave(&mouse_lock);
    mouse_state.x = 0;
    mouse_state.y = 0;
    mouse_state.wheel = 0;
    spin_unlock_irqrestore(&mouse_lock, irq_flags);
}

static struct ps2_mouse_driver drv_ps2_mouse = {
    .mouse_type = PS2_MOUSE,
    .get_state = mouse_get_state,
    .reset_deltas = mouse_reset_deltas,
    .mouse_handler= ps2_mouse_handler,
};

struct ps2_mouse_driver *return_ps2_mouse_driver(void) {
    mouse_init();
    drv_ps2_mouse.mouse_type = mouse_state.has_wheel ? 3 : 0;
    return &drv_ps2_mouse;
}

struct driver *return_meta_ps2_mouse_driver(void) {
    static struct driver meta = {
        .name = "PS/2 Mouse Driver",
        .type = MOUSE_DRIVER,
        .sub_type = PS2_MOUSE,
        .status = DRIVER_STATUS_UNINITIALIZED,
        .dependencies = { NULL },
        .dependency_count = 0,
        .self = &drv_ps2_mouse,
        .init = (void *)return_ps2_mouse_driver,
    };
    return &meta;
}
