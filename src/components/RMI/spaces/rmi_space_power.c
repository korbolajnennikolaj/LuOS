// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi_spaces.h"
#include "components/ACPI/power.h"
#include "components/logger.h"

#include <string.h>

static int ret_int(rmi_value_t *ret, int cap, int64_t v) {
    if (cap < 1) return RMI_ERR_TOOBIG;
    rmi_value_clear(&ret[0]);
    ret[0].type = RMI_INT;
    ret[0].u.i = v;
    return 1;
}

static rmi_space_t self(void) {
    return rmi_import(RMI_NAMED, "power");
}

static const char *reason_arg(const rmi_value_t *a, int n, const char *def) {
    for (int i = 0; i < n; i++)
        if (a[i].type == RMI_STR && a[i].u.s) return a[i].u.s;
    return def;
}

static int pfn_shutdown(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)ret;
    (void)cap;
    rmi_value_t reason;
    rmi_value_clear(&reason);
    reason.type = RMI_STR;
    reason.u.s = reason_arg(a, n, "rmi");
    rmi_space_t sp = self();
    if (sp) rmi_publish(sp, "shutdown", &reason, 1);
    LOG_INFO("rmi: power.shutdown (%s)", reason.u.s);
    if (!acpi_shutdown()) return RMI_ERR_IO;
    return RMI_ERR_IO;
}

static int pfn_reboot(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)ret;
    (void)cap;
    rmi_value_t reason;
    rmi_value_clear(&reason);
    reason.type = RMI_STR;
    reason.u.s = reason_arg(a, n, "rmi");
    rmi_space_t sp = self();
    if (sp) rmi_publish(sp, "reboot", &reason, 1);
    LOG_INFO("rmi: power.reboot (%s)", reason.u.s);
    acpi_reboot();
    return RMI_ERR_IO;
}

static int pget_can_shutdown(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    uint8_t a_type = 0, b_type = 0;
    return ret_int(ret, cap, acpi_find_s5_sleep_type(&a_type, &b_type) ? 1 : 0);
}

static int pget_can_reboot(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    return ret_int(ret, cap, 1);
}

static int pget_s5(void *ctx, const rmi_value_t *a, int n, rmi_value_t *ret, int cap) {
    (void)ctx;
    (void)a;
    (void)n;
    uint8_t a_type = 0, b_type = 0;
    if (!acpi_find_s5_sleep_type(&a_type, &b_type)) return RMI_ERR_NOENT;
    return ret_int(ret, cap, (int64_t)((uint16_t)a_type | ((uint16_t)b_type << 8)));
}

static const struct rmi_sym_def power_syms[] = {
    RMI_VAR_GETTER("can_shutdown", RMI_BOOL, RMI_ACCESS_PUBLIC_READ, pget_can_shutdown, NULL),
    RMI_VAR_GETTER("can_reboot", RMI_BOOL, RMI_ACCESS_PUBLIC_READ, pget_can_reboot, NULL),
    RMI_VAR_GETTER("s5_slp_typ", RMI_INT, RMI_ACCESS_PRIVATE, pget_s5, NULL),
    RMI_EVENT_DEF("shutdown", "(reason:str)"),
    RMI_EVENT_DEF("reboot", "(reason:str)"),
    RMI_FUNC_DEF("shutdown", RMI_ACCESS_PUBLIC_READ, pfn_shutdown, NULL, "(reason:str)"),
    RMI_FUNC_DEF("reboot", RMI_ACCESS_PUBLIC_READ, pfn_reboot, NULL, "(reason:str)"),
    RMI_SYM_LAST,
};

RMI_SPACE_REGISTER(power, "ACPI shutdown and reboot", RMI_ACCESS_PUBLIC_READ, power_syms);
