// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#ifndef LUOS_RMI_THREAD_HPP
#define LUOS_RMI_THREAD_HPP

#include <rmi/thread.h>
#include <stdlib.h>
#include <errno.h>

namespace rmi {

/** Nonrecursive native mutex with RAII-compatible lock/unlock. */
class mutex {
    friend class condition_variable;
    struct rmi_mutex storage_ = {};
public:
    mutex() = default;
    mutex(const mutex&) = delete;
    mutex& operator=(const mutex&) = delete;
    void lock() noexcept {
        if (rmi_mutex_lock(&storage_) != 0) abort();
    }
    bool try_lock() noexcept {
        int rc = rmi_mutex_trylock(&storage_);
        if (rc == EBUSY) return false;
        if (rc != 0) abort();
        return true;
    }
    void unlock() noexcept {
        if (rmi_mutex_unlock(&storage_) != 0) abort();
    }
};

template<class Mutex> class lock_guard {
    friend class condition_variable;
    Mutex& m_;
public:
    explicit lock_guard(Mutex& m) noexcept : m_(m) { m_.lock(); }
    ~lock_guard() { m_.unlock(); }
    lock_guard(const lock_guard&) = delete;
    lock_guard& operator=(const lock_guard&) = delete;
};

/** Wait while holding a lock_guard<mutex>; recheck the predicate on wake. */
class condition_variable {
    struct rmi_cond storage_ = {};
public:
    condition_variable() = default;
    condition_variable(const condition_variable&) = delete;
    condition_variable& operator=(const condition_variable&) = delete;
    void wait(lock_guard<mutex>& guard) noexcept {
        if (rmi_cond_wait(&storage_, &guard.m_.storage_) != 0) abort();
    }
    void notify_one() noexcept {
        if (rmi_cond_signal(&storage_) != 0) abort();
    }
    void notify_all() noexcept {
        if (rmi_cond_broadcast(&storage_) != 0) abort();
    }
};

/** Unique join handle; destruction waits for completion. */
class thread {
    rmi_thread_t handle_ = {};
public:
    thread() = default;
    thread(const thread&) = delete;
    thread& operator=(const thread&) = delete;
    thread(thread&& other) noexcept : handle_(other.handle_) { other.handle_ = {}; }
    thread& operator=(thread&& other) noexcept {
        if (this != &other) {
            if (joinable() && join() != 0) abort();
            handle_ = other.handle_;
            other.handle_ = {};
        }
        return *this;
    }
    ~thread() { if (joinable() && join() != 0) abort(); }
    bool joinable() const noexcept { return handle_ != nullptr; }
    int start(void *(*entry)(void *), void *arg = nullptr) noexcept {
        if (joinable()) return EBUSY;
        return rmi_thread_create(&handle_, entry, arg);
    }
    int join(void **result = nullptr) noexcept {
        if (!joinable()) return EINVAL;
        int rc = rmi_thread_join(handle_, result);
        if (!rc) handle_ = {};
        return rc;
    }
};

} // namespace rmi
#endif
