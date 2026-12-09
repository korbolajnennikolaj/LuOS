// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "rmi_internal.h"
#include "components/logger.h"
#include "kernel/proc/linux_abi.h"
#include "kernel/proc/process.h"
#include "kernel/scheduler/scheduler.h"
#include "kernel/scheduler/task.h"

#include <string.h>

bool rmi_script_lang(int lang) {
    return lang == RMI_LANG_LUA || lang == RMI_LANG_PYTHON;
}

int rmi_script_servant_start(struct rmi_space *sp) {
    if (!sp) return RMI_ERR_INVAL;
    if (!rmi_script_lang(sp->lang)) return RMI_ERR_INVAL;
    int r = rmi_servant_start_image(sp, RMI_SCRIPT_SERVANT);
    if (r != RMI_OK) {
        LOG_WARNING("rmi: '%s': cannot start the script runtime (%s)", sp->name, rmi_strerror(r));
        return r;
    }
    return rmi_servant_load(sp);
}

int rmi_script_attach(struct rmi_space *sp, struct process *proc) {
    if (!sp || !proc) return RMI_ERR_INVAL;
    if (!rmi_script_lang(sp->lang)) return RMI_ERR_PERM;
    return rmi_servant_attach(sp, proc) ? RMI_OK : RMI_ERR_ACCESS;
}
