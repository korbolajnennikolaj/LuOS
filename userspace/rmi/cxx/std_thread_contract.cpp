// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include <thread>
#include <mutex>
#include <cstdio>
#include <exception>
#include <chrono>
#include <condition_variable>
#include <atomic>

extern "C" unsigned long __isoc23_strtoul(const char *, char **, int);

static std::mutex m;
static unsigned x;
static std::condition_variable cv;
static std::atomic<bool> waiting{false};
static bool ready;

static void nested_throw(int value) {
    std::lock_guard<std::mutex> g(m);
    throw value;
}

int main() {
    char *end = nullptr;
    if (__isoc23_strtoul("123", &end, 10) != 123 || *end) return 4;
    if (__isoc23_strtoul("0b101", &end, 0) != 5 || *end) return 5;
    if (std::thread::hardware_concurrency() < 1) return 2;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    auto worker = [] {
        for (unsigned i = 0; i < 5000; ++i) {
            std::lock_guard<std::mutex> g(m);
            ++x;
        }
        std::this_thread::yield();
        try { nested_throw(7); }
        catch (int value) {
            if (value != 7) std::terminate();
            std::lock_guard<std::mutex> g(m);
            ++x;
        }
    };
    std::thread a(worker), b(worker);
    a.join();
    b.join();
    if (x != 10002) return 1;
    std::thread waiter([] {
        std::unique_lock<std::mutex> lock(m);
        waiting.store(true, std::memory_order_release);
        cv.wait(lock, [] { return ready; });
        ++x;
    });
    while (!waiting.load(std::memory_order_acquire)) std::this_thread::yield();
    {
        std::lock_guard<std::mutex> lock(m);
        ready = true;
        cv.notify_one();
    }
    waiter.join();
    if (x != 10003) return 3;
    std::puts("REAL STD THREAD CONTRACT PASS");
    return 0;
}
