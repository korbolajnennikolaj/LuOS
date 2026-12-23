// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#ifndef LUOS_RMI_SPACES_H
#define LUOS_RMI_SPACES_H

#include "rmi.h"

#ifdef __cplusplus
extern "C" {
#endif

struct rmi_sym_def {
    const char *name;
    int kind;
    int type;
    const char *sig;
    int access;
    rmi_fn_t fn;
    void *ctx;
    const char *init;
    int flags;
};

struct rmi_space_def {
    const char *name;
    const char *desc;
    int default_access;
    const struct rmi_sym_def *syms;
};

_Static_assert(sizeof(struct rmi_space_def) % _Alignof(struct rmi_space_def) == 0,
               "struct rmi_space_def must be a multiple of its alignment");

#define RMI_SYM_LAST { NULL, 0, 0, NULL, 0, NULL, NULL, NULL, 0 }

#define RMI_SPACE_REGISTER(name, desc, access, syms) \
    static const struct rmi_space_def rmi_def_##name \
        __attribute__((used, section(".rmi_spaces"), aligned(8))) = { \
        #name, desc, access, syms \
    }

#define RMI_VAR_DEF(nm, tp, acc, init_text) { nm, RMI_SYM_VAR, tp, NULL, acc, NULL, NULL, init_text, 0 }
#define RMI_VAR_GETTER(nm, tp, acc, getter, ctx) { nm, RMI_SYM_VAR, tp, NULL, acc, getter, ctx, NULL, RMI_SYM_DYNAMIC }
#define RMI_FUNC_DEF(nm, acc, f, ctx, sig_text) { nm, RMI_SYM_FUNC, RMI_NIL, sig_text, acc, f, ctx, NULL, 0 }
#define RMI_FUNC_ASYNC(nm, acc, f, ctx, sig_text) \
    { nm, RMI_SYM_FUNC, RMI_NIL, sig_text, acc, f, ctx, NULL, RMI_SYM_ASYNC }
#define RMI_FUNC_DECL(nm, sig_text) { nm, RMI_SYM_FUNC, RMI_NIL, sig_text, RMI_ACCESS_PUBLIC_READ, NULL, NULL, NULL, 0 }
#define RMI_EVENT_DEF(nm, sig_text) { nm, RMI_SYM_EVENT, RMI_NIL, sig_text, RMI_ACCESS_PUBLIC_READ, NULL, NULL, NULL, 0 }
#define RMI_BUF_DEF(nm, acc, size_text) { nm, RMI_SYM_VAR, RMI_BYTES, NULL, acc, NULL, NULL, size_text, RMI_SYM_SHARED }

void rmi_init(void);
void rmi_space_usb_init(void);
void rmi_space_audio_init(void);
struct process;
void rmi_space_audio_on_exit(struct process *p);
void rmi_space_keyboard_init(void);
struct process *rmi_caller(void);
int rmi_publish_kernel(rmi_space_t sp, const char *event, const rmi_value_t *args, int nargs);

#ifdef __cplusplus
}
#endif

#endif
