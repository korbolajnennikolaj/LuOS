// SPDX-License-Identifier: MIT

#include "rmi_native.h"
#include <msr.h>
#include "rmi_proto.h"
#include "kernel/proc/futex.h"
#include "kernel/scheduler/scheduler.h"

static long translate(int r) {
    switch (r) {
        case -LX_EAGAIN: return RMI_ERR_AGAIN;
        case -LX_ENOMEM: return RMI_ERR_NOMEM;
        case -LX_EINTR: return RMI_ERR_INTR;
        case -LX_ETIMEDOUT: return RMI_ERR_TIMEOUT;
        default: return r < 0 ? RMI_ERR_INVAL : r;
    }
}

static long create(struct process *p, const uint64_t a[4]) {
    if (!a[0] || a[0] >= USER_LIMIT || a[1] < 8 || a[1] >= USER_LIMIT ||
        (a[1] & 15) != 8 || a[2] >= USER_LIMIT || a[3] >= USER_LIMIT)
        return RMI_ERR_INVAL;
    uint64_t f = spin_lock_irqsave(&p->native_lock);
    struct native_completion *rec = NULL;
    if (!p->exiting) {
        for (int i = 0; i < PROC_RMI_THREADS; i++) {
            if (p->native[i].tid) continue;
            rec = &p->native[i];
            *rec = (struct native_completion){ .tid = -1, .argument = a[2] };
            break;
        }
    }
    spin_unlock_irqrestore(&p->native_lock, f);
    if (!rec) return RMI_ERR_AGAIN;
    int tid = proc_native_start(p, rec, a[0], a[1], a[2], a[3]);
    if (tid < 0) {
        f = spin_lock_irqsave(&p->native_lock);
        rec->tid = 0;
        spin_unlock_irqrestore(&p->native_lock, f);
    }
    return translate(tid);
}

void proc_native_finish(struct task *t) {
    struct process *p = t->proc;
    struct native_completion *rec = &p->native[t->native_slot - 1];
    uint64_t f = spin_lock_irqsave(&p->native_lock);
    __atomic_store_n(&rec->done, 1, __ATOMIC_RELEASE);
    scheduler_wake_all(rec);
    spin_unlock_irqrestore(&p->native_lock, f);
}

static long operate(struct process *p, uint64_t tid, int join) {
    if (!tid || tid > 0x7fffffff) return RMI_ERR_INVAL;
    struct task *self = current_task();
    if (join && tid == self->tid) return RMI_ERR_LOOP;
    uint64_t f = spin_lock_irqsave(&p->native_lock);
    long result = RMI_ERR_NOENT;
    for (int i = 0; i < PROC_RMI_THREADS; i++) {
        struct native_completion *rec = &p->native[i];
        if (rec->tid != (int)tid) continue;
        if (!join) {
            __atomic_store_n(&rec->cancel, 1, __ATOMIC_RELEASE);
            result = RMI_OK;
            break;
        }
        if (rec->joining) {
            result = RMI_ERR_BUSY;
            break;
        }
        rec->joining = 1;
        while (!__atomic_load_n(&rec->done, __ATOMIC_ACQUIRE)) {
            if (self->kill_pending || p->exiting) {
                rec->joining = 0;
                result = RMI_ERR_INTR;
                goto out;
            }
            spin_unlock_irqrestore(&p->native_lock, f);
            scheduler_wait(rec, &rec->done, 0);
            f = spin_lock_irqsave(&p->native_lock);
        }
        result = (long)rec->argument;
        rec->tid = 0;
        break;
    }
out:
    spin_unlock_irqrestore(&p->native_lock, f);
    return result;
}

long rmi_native_dispatch(struct process *p, const struct rmi_msg *m) {
    const uint64_t *a = m->aux;
    struct task *self = current_task();
    switch (m->op) {
        case RMI_OP_THREAD_CREATE: return create(p, a);
        case RMI_OP_THREAD_EXIT:
            proc_thread_exit(0);
        case RMI_OP_THREAD_JOIN: return operate(p, a[0], 1);
        case RMI_OP_THREAD_CANCEL: return operate(p, a[0], 0);
        case RMI_OP_THREAD_CANCELLED:
            return self->native_slot &&
                   __atomic_load_n(&p->native[self->native_slot-1].cancel, __ATOMIC_ACQUIRE);
        case RMI_OP_THREAD_INIT_TLS: {
            /* Only the current process's initial thread can install its TCB.
             * The word at FS:0 is the user thread pointer in the static ABI.
             * Neither it nor the user TLS template is followed by the kernel. */
            if (self->native_slot || self->fs_base) return RMI_ERR_BUSY;
            if (!a[0] || (a[0] & 15) || !user_range_ok(a[0], sizeof(uint64_t)) ||
                a[1] || a[2] || a[3]) return RMI_ERR_INVAL;
            uint64_t word;
            if (copy_from_user(&word, a[0], sizeof(word)) || word != a[0]) return RMI_ERR_INVAL;
            uint64_t f = spin_lock_irqsave(&p->native_lock);
            self->fs_base = a[0];
            wrmsr(MSR_IA32_FS_BASE, a[0]);
            spin_unlock_irqrestore(&p->native_lock, f);
            return RMI_OK;
        }
        case RMI_OP_THREAD_TLS: return (long)self->fs_base;
        case RMI_OP_THREAD_SELF: return self->tid;
        case RMI_OP_FUTEX_WAIT:
        case RMI_OP_FUTEX_WAKE:
            if (!a[0] || (a[0] & 3) || !user_range_ok(a[0], 4)) return RMI_ERR_INVAL;
            if (m->op == RMI_OP_FUTEX_WAKE) {
                if (a[1] > 0x7fffffff) return RMI_ERR_INVAL;
                return futex_wake(p, a[0], (int)a[1], ~0u);
            }
            if (a[1] > 0xffffffffu) return RMI_ERR_INVAL;
            return translate(futex_wait(p, a[0], (uint32_t)a[1], m->timeout_ms, ~0u));
        default: return RMI_ERR_NOSYS;
    }
}
