// SPDX-License-Identifier: MIT
// Build the opt-in event_contract target; run this program in LuOS ring 3.
#include "rmi_sys.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int callbacks;
static void count_event(void *ctx, const rmi_value_t *args, int n) {
    (void)ctx;
    (void)args;
    (void)n;
    callbacks++;
}

static int poll_into(int sub, unsigned char *buf, uint32_t cap, struct rmi_msg *msg) {
    rmi_msg_init(msg, RMI_OP_POLL_EVENT);
    msg->aux[0] = (uint64_t)sub;
    msg->buf = (uint64_t)(uintptr_t)buf;
    msg->buf_cap = cap;
    return rmi_doorbell(msg);
}

int main(void) {
    char name[RMI_NAME_MAX];
    snprintf(name, sizeof(name), "test.event_contract.%d", getpid());
    rmi_space_t sp = rmi_import(RMI_GLOBAL, name);
    if (!sp) return 1;
    int sid = rmi_subscribe(sp, "sample", count_event, NULL);
    if (sid <= 0) { rmi_unload(sp); return 2; }
    int status = 0;
    rmi_value_t value = {.type = RMI_INT};
    value.u.i = 73;
    unsigned char frame[32], expected[32];
    int need = rmi_wire_encode(expected, sizeof(expected), &value, 1);
    struct rmi_msg msg;
    if (need <= 0) { status = 3; goto out; }
    if (rmi_publish(sp, "sample", &value, 1) != RMI_OK) { status = 4; goto out; }
    if (poll_into(sid, frame, (uint32_t)need - 1, &msg) != RMI_ERR_TOOBIG || msg.buf_len != 0) {
        status = 5; goto out;
    }
    if (poll_into(sid, frame, (uint32_t)need, &msg) != RMI_OK ||
        msg.buf_len != (uint32_t)need || msg.aux[0] != (uint64_t)sid || msg.aux[1] != 1 ||
        strcmp(msg.name, "sample") != 0 || memcmp(frame, expected, (size_t)need) != 0) {
        status = 6; goto out;
    }
    if (poll_into(sid, frame, sizeof(frame), &msg) != RMI_ERR_TIMEOUT || callbacks != 0) {
        status = 7; goto out;
    }
    if (rmi_call_async(sp, "not_defined", NULL, 0, NULL, NULL) != RMI_ERR_NOENT) status = 8;
out:
    if (rmi_unsubscribe(sp, "sample", sid) != RMI_OK && !status) status = 9;
    if (rmi_unload(sp) != RMI_OK && !status) status = 10;
    printf("RMI event/async contract: %d\n", status);
    return status;
}
