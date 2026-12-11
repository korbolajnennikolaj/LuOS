// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "py/mphal.h"
#include "stdio.h"
#include "string.h"
#include "unistd.h"
#include "time.h"
#include "py/misc.h"
#include "shared/readline/readline.h"

// ----------------------------------------------------------------------
// Output: fds 1/2 are the console of the process (the kernel installs
// them for every spawned process), so MicroPython writes to the same
// screen the kernel shell writes to.
// ----------------------------------------------------------------------

mp_uint_t mp_hal_stdout_tx_strn(const char *str, size_t len) {
    size_t done = 0;
    while (done < len) {
        long n = write(1, str + done, len - done);
        if (n <= 0) break;
        done += (size_t)n;
    }
    return (mp_uint_t)done;
}

void mp_hal_stdout_tx_str(const char *str) {
    mp_hal_stdout_tx_strn(str, strlen(str));
}

void mp_hal_stdout_tx_strn_cooked(const char *str, size_t len) {
    size_t start = 0;
    for (size_t i = 0; i <= len; i++) {
        if (i == len || str[i] == '\n') {
            if (i > start) mp_hal_stdout_tx_strn(str + start, i - start);
            if (i < len) mp_hal_stdout_tx_strn("\r\n", 2);
            start = i + 1;
        }
    }
}

// ----------------------------------------------------------------------
// Input: fd 0 is the console, and the kernel line editor (echo,
// Backspace, Ctrl+D/Ctrl+C) is shared with the Lua io library.
// ----------------------------------------------------------------------

int mp_luos_readline(struct _vstr_t *line, const char *prompt) {
    (void)prompt;
    for (;;) {
        char ch;
        long n = read(0, &ch, 1);
        if (n <= 0) return CHAR_CTRL_D;
        if (ch == '\n' || ch == '\r') return 0;
        vstr_add_strn((vstr_t *)line, &ch, 1);
    }
}

int mp_hal_stdin_rx_chr(void) {
    unsigned char ch;
    long n = read(0, &ch, 1);
    if (n <= 0) return CHAR_CTRL_D;
    return (int)ch;
}

// ----------------------------------------------------------------------
// Time / delays
// ----------------------------------------------------------------------

mp_uint_t mp_hal_ticks_ms(void) {
    return (mp_uint_t)uptime_ms();
}

mp_uint_t mp_hal_ticks_us(void) {
    return (mp_uint_t)(monotonic_ns() / 1000ULL);
}

mp_uint_t mp_hal_ticks_cpu(void) {
    uint32_t lo, hi;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((mp_uint_t)hi << 32) | lo;
}

void mp_hal_delay_ms(mp_uint_t ms) {
    sleep_ms((uint64_t)ms);
}

void mp_hal_delay_us(mp_uint_t us) {
    if (us < 1000) {
        uint64_t end = monotonic_ns() + (uint64_t)us * 1000ULL;
        while ((int64_t)(monotonic_ns() - end) < 0) asm volatile("pause");
        return;
    }
    sleep_ms(((uint64_t)us + 999) / 1000);
}
