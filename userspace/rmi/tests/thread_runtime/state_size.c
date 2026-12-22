// SPDX-License-Identifier: MIT
#include "rmi_thread_state.h"
#include <stddef.h>

size_t state_size(void) {
    return sizeof(struct rmi_thread_state);
}
