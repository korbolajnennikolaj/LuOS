// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include <rmi/thread.hpp>
#include <stdio.h>
#include <stdint.h>
#include <rmi/scheduler.h>

static rmi::mutex mutex;
static unsigned total;
static rmi::condition_variable cv;
static bool ready;
static unsigned waiting;

static void *waiter(void *) {
    rmi::lock_guard<rmi::mutex> guard(mutex);
    __atomic_store_n(&waiting, 1, __ATOMIC_RELEASE);
    while (!ready) cv.wait(guard);
    ++total;
    return nullptr;
}

static void *worker(void *opaque) {
    for (unsigned i = 0; i < 10000; ++i) {
        rmi::lock_guard<rmi::mutex> guard(mutex);
        ++total;
    }
    return opaque;
}

int main(int, char **) {
    rmi::thread a, b;
    if (a.start(worker, reinterpret_cast<void *>(uintptr_t(7))) ||
        b.start(worker, reinterpret_cast<void *>(uintptr_t(11)))) return 1;
    void *first = nullptr, *second = nullptr;
    if (a.join(&first) || b.join(&second)) return 2;
    if (total != 20000 || uintptr_t(first) != 7 || uintptr_t(second) != 11) return 3;
    {
        rmi::thread c;
        if (c.start(worker)) return 4;
        // destruction joins
    }
    if (total != 30000) return 5;
    rmi::thread d;
    if (d.start(waiter)) return 6;
    while (!__atomic_load_n(&waiting, __ATOMIC_ACQUIRE)) rmi_scheduler_yield();
    {
        rmi::lock_guard<rmi::mutex> guard(mutex);
        if (mutex.try_lock()) return 7;
        ready = true;
        cv.notify_one();
    }
    if (d.join() || total != 30001) return 8;
    puts("CPP THREAD CONTRACT PASS");
    return 0;
}
