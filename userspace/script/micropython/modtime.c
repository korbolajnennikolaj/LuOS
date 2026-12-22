// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// The LuOS time module uses the RMI wall and monotonic clocks.
// Local calendar time is UTC; LuOS has no timezone database.

#include "py/obj.h"
#include "py/runtime.h"
#include "py/mphal.h"
#include "py/smallint.h"
#include "py/mperrno.h"
#include <time.h>

#define TICKS_MASK ((mp_uint_t)MICROPY_PY_TIME_TICKS_PERIOD - 1)

#include "mp_kernel.h"
#include "mphalport.h"

// time.sleep(seconds) — seconds may be a float
static mp_obj_t mod_time_sleep(mp_obj_t seconds_obj) {
    mp_float_t seconds = mp_obj_get_float(seconds_obj);
    if (seconds > 0) {
        mp_hal_delay_ms((mp_uint_t)(seconds * 1000));
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_time_sleep_obj, mod_time_sleep);

static mp_obj_t mod_time_sleep_ms(mp_obj_t ms_obj) {
    mp_int_t ms = mp_obj_get_int(ms_obj);
    if (ms > 0) {
        mp_hal_delay_ms((mp_uint_t)ms);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_time_sleep_ms_obj, mod_time_sleep_ms);

static mp_obj_t mod_time_sleep_us(mp_obj_t us_obj) {
    mp_int_t us = mp_obj_get_int(us_obj);
    if (us > 0) {
        mp_hal_delay_us((mp_uint_t)us);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_time_sleep_us_obj, mod_time_sleep_us);

// time.ticks_ms() — monotonic millisecond counter since boot (TSC)
static mp_obj_t mod_time_ticks_ms(void) {
    return MP_OBJ_NEW_SMALL_INT(mp_kernel_uptime_ms() & TICKS_MASK);
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_time_ticks_ms_obj, mod_time_ticks_ms);

static mp_obj_t mod_time_ticks_us(void) {
    return MP_OBJ_NEW_SMALL_INT(mp_hal_ticks_us() & TICKS_MASK);
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_time_ticks_us_obj, mod_time_ticks_us);

static mp_obj_t mod_time_ticks_cpu(void) {
    return MP_OBJ_NEW_SMALL_INT(mp_hal_ticks_cpu() & TICKS_MASK);
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_time_ticks_cpu_obj, mod_time_ticks_cpu);

static mp_obj_t mod_time_ticks_diff(mp_obj_t a_obj, mp_obj_t b_obj) {
    mp_uint_t a = mp_obj_get_int(a_obj);
    mp_uint_t b = mp_obj_get_int(b_obj);
    mp_uint_t half = (TICKS_MASK + 1) / 2;
    return MP_OBJ_NEW_SMALL_INT((mp_int_t)((a - b + half) & TICKS_MASK) - (mp_int_t)half);
}
static MP_DEFINE_CONST_FUN_OBJ_2(mod_time_ticks_diff_obj, mod_time_ticks_diff);

static mp_obj_t mod_time_ticks_add(mp_obj_t a_obj, mp_obj_t delta_obj) {
    mp_uint_t a = mp_obj_get_int(a_obj);
    mp_int_t delta = mp_obj_get_int(delta_obj);
    mp_int_t half = (TICKS_MASK + 1) / 2;
    if (delta <= -half || delta >= half) mp_raise_ValueError(MP_ERROR_TEXT("ticks interval overflow"));
    return MP_OBJ_NEW_SMALL_INT((a + (mp_uint_t)delta) & TICKS_MASK);
}
static MP_DEFINE_CONST_FUN_OBJ_2(mod_time_ticks_add_obj, mod_time_ticks_add);

static uint64_t wall_ns(void) {
    uint64_t now = realtime_ns();
    if (!now) mp_raise_OSError(MP_EIO);
    return now;
}

static mp_obj_t mod_time_time(void) {
    return mp_obj_new_int_from_ull(wall_ns() / 1000000000ULL);
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_time_time_obj, mod_time_time);

static mp_obj_t mod_time_time_ns(void) {
    return mp_obj_new_int_from_ull(wall_ns());
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_time_time_ns_obj, mod_time_time_ns);

static mp_obj_t mod_time_monotonic(void) {
    return mp_obj_new_float((mp_float_t)monotonic_ns() / 1e9);
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_time_monotonic_obj, mod_time_monotonic);

static mp_obj_t mod_time_monotonic_ns(void) {
    return mp_obj_new_int_from_ull(monotonic_ns());
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_time_monotonic_ns_obj, mod_time_monotonic_ns);

static mp_obj_t mod_time_calendar(size_t n_args, const mp_obj_t *args) {
    time_t ts = n_args && args[0] != mp_const_none ? (time_t)mp_obj_get_int(args[0]) : (time_t)(wall_ns() / 1000000000ULL);
    // Bound the calendar to the supported four-digit civil-year range.
    if (ts < -62135596800LL || ts > 253402300799LL) mp_raise_ValueError(MP_ERROR_TEXT("timestamp out of range"));
    struct tm tm;
    if (!gmtime_r(&ts, &tm)) mp_raise_OSError(MP_EIO);
    mp_obj_t fields[] = {
        mp_obj_new_int(tm.tm_year + 1900), mp_obj_new_int(tm.tm_mon + 1),
        mp_obj_new_int(tm.tm_mday), mp_obj_new_int(tm.tm_hour), mp_obj_new_int(tm.tm_min),
        mp_obj_new_int(tm.tm_sec), mp_obj_new_int((tm.tm_wday + 6) % 7), mp_obj_new_int(tm.tm_yday + 1),
    };
    return mp_obj_new_tuple(MP_ARRAY_SIZE(fields), fields);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mod_time_calendar_obj, 0, 1, mod_time_calendar);

static mp_obj_t mod_time_mktime(mp_obj_t obj) {
    mp_obj_t *fields;
    mp_obj_get_array_fixed_n(obj, 8, &fields);
    mp_int_t year = mp_obj_get_int(fields[0]), month = mp_obj_get_int(fields[1]);
    mp_int_t day = mp_obj_get_int(fields[2]), hour = mp_obj_get_int(fields[3]);
    mp_int_t minute = mp_obj_get_int(fields[4]), second = mp_obj_get_int(fields[5]);
    if (year < 1 || year > 9999 || month < 1 || month > 12 || day < 1 || day > 31 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59)
        mp_raise_ValueError(MP_ERROR_TEXT("invalid calendar date"));
    struct tm tm = { .tm_year = year - 1900, .tm_mon = month - 1, .tm_mday = day,
        .tm_hour = hour, .tm_min = minute, .tm_sec = second };
    time_t ts = mktime(&tm);
    struct tm check;
    if (!gmtime_r(&ts, &check) || check.tm_year != year - 1900 || check.tm_mon != month - 1 || check.tm_mday != day)
        mp_raise_ValueError(MP_ERROR_TEXT("invalid calendar date"));
    return mp_obj_new_int_from_ll(ts);
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_time_mktime_obj, mod_time_mktime);

static const mp_rom_map_elem_t time_module_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_time) },
    { MP_ROM_QSTR(MP_QSTR_sleep), MP_ROM_PTR(&mod_time_sleep_obj) },
    { MP_ROM_QSTR(MP_QSTR_sleep_ms), MP_ROM_PTR(&mod_time_sleep_ms_obj) },
    { MP_ROM_QSTR(MP_QSTR_sleep_us), MP_ROM_PTR(&mod_time_sleep_us_obj) },
    { MP_ROM_QSTR(MP_QSTR_ticks_ms), MP_ROM_PTR(&mod_time_ticks_ms_obj) },
    { MP_ROM_QSTR(MP_QSTR_ticks_us), MP_ROM_PTR(&mod_time_ticks_us_obj) },
    { MP_ROM_QSTR(MP_QSTR_ticks_diff), MP_ROM_PTR(&mod_time_ticks_diff_obj) },
    { MP_ROM_QSTR(MP_QSTR_ticks_add), MP_ROM_PTR(&mod_time_ticks_add_obj) },
    { MP_ROM_QSTR(MP_QSTR_time), MP_ROM_PTR(&mod_time_time_obj) },
    { MP_ROM_QSTR(MP_QSTR_time_ns), MP_ROM_PTR(&mod_time_time_ns_obj) },
    { MP_ROM_QSTR(MP_QSTR_monotonic), MP_ROM_PTR(&mod_time_monotonic_obj) },
    { MP_ROM_QSTR(MP_QSTR_monotonic_ns), MP_ROM_PTR(&mod_time_monotonic_ns_obj) },
    { MP_ROM_QSTR(MP_QSTR_ticks_cpu), MP_ROM_PTR(&mod_time_ticks_cpu_obj) },
    { MP_ROM_QSTR(MP_QSTR_gmtime), MP_ROM_PTR(&mod_time_calendar_obj) },
    { MP_ROM_QSTR(MP_QSTR_localtime), MP_ROM_PTR(&mod_time_calendar_obj) },
    { MP_ROM_QSTR(MP_QSTR_mktime), MP_ROM_PTR(&mod_time_mktime_obj) },
};
static MP_DEFINE_CONST_DICT(time_module_globals, time_module_globals_table);

const mp_obj_module_t mp_module_time = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&time_module_globals,
};

MP_REGISTER_MODULE(MP_QSTR_time, mp_module_time);
