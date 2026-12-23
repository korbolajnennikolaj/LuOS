// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

// rmi_script_wraps.h — what the typed script modules of `rmi` contain.
//
// The root library of every script language offers the generic
// call(space, symbol, args) escape hatch. On top of it the script
// libraries expose one module per kernel space (`rmi.fs`,
// `rmi.process`, `rmi.time` ...), so that scripts get the same typed
// entry points the Rust and C libraries have. This header is the single
// description both interpreters are built from:
//   - userspace/script/lua/luos_rmi.c           (Lua)
//   - userspace/script/micropython/modrmi.c      (MicroPython)
//
// A wrap is a thin, data-driven binding: the arguments are forwarded to
// the space symbol unchanged and the results come back as they are.
// Helpers that combine several calls (fs.read_file, process.spawn with
// a list of arguments) are written by hand in each binding.

#ifndef LUOS_RMI_SCRIPT_WRAPS_H
#define LUOS_RMI_SCRIPT_WRAPS_H

struct rmi_script_wrap {
    const char *name; /* name in the script module */
    const char *sym;  /* symbol of the space; NULL: same as the name */
    int var;          /* 1: variable read with rmi_get(); 0: function */
};

struct rmi_script_module {
    const char *space; /* name of the kernel space */
    const struct rmi_script_wrap *wraps;
};

struct rmi_script_const {
    const char *space; /* module the constant belongs to; NULL row: end */
    const char *name;
    long value;
};

#define RMI_W(name) { name, NULL, 0 }             /* function, same symbol */
#define RMI_WA(name, sym) { name, sym, 0 }        /* function under another name */
#define RMI_V(name) { name, NULL, 1 }             /* variable, read as a value */
#define RMI_W_END { NULL, NULL, 0 }

static const struct rmi_script_wrap rmi_wraps_audio[] = {
    RMI_V("device_count"), RMI_V("default_device"), RMI_V("route_mask"),
    RMI_W("devices"),      RMI_W("device"),        RMI_W("volume"),      RMI_W("set_volume"),
    RMI_W("mute"),         RMI_W("set_mute"),      RMI_W("tone"),        RMI_W("route_add"),
    RMI_W("route_remove"), RMI_W("route_reset"),   RMI_W("set_output_mode"),
    RMI_W("open"),         RMI_W("write"),         RMI_W("start"),       RMI_W("stop"),
    RMI_W("drain"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_console[] = {
    RMI_V("width"), RMI_V("height"),
    RMI_W("write"), RMI_W("clear"), RMI_W("resolution"), RMI_W("set_resolution"), RMI_W("cursor"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_display[] = {
    RMI_V("width"), RMI_V("height"), RMI_V("pitch"), RMI_V("headless"),
    RMI_W("info"),  RMI_W("set_resolution"), RMI_W("clear"), RMI_W("blit"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_fs[] = {
    RMI_W("open"),   RMI_W("close"),  RMI_W("read"),   RMI_W("write"),  RMI_W("lseek"),
    RMI_W("stat"),   RMI_W("list"),   RMI_W("unlink"), RMI_W("rmdir"),   RMI_W("mkdir"),
    RMI_W("rename"), RMI_W("truncate"), RMI_W("ftruncate"),
    RMI_W("getcwd"), RMI_W("chdir"),  RMI_W("mounts"), RMI_W("mount"),  RMI_W("umount"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_gpu[] = {
    RMI_V("device_count"), RMI_V("monitor_count"), RMI_V("stack_started"),
    RMI_V("desktop_width"), RMI_V("desktop_height"),
    RMI_W("devices"),     RMI_W("device"),      RMI_W("monitors"),   RMI_W("monitor"),
    RMI_W("modes"),       RMI_W("set_mode"),    RMI_W("set_mode_wh"), RMI_W("enable"),
    RMI_W("disable"),     RMI_W("brightness"),  RMI_W("move"),       RMI_W("layout_auto"),
    RMI_W("clone"),       RMI_W("start_stack"), RMI_W("stack_status"), RMI_W("drivers"),
    RMI_W("client_open"), RMI_W("client_close"), RMI_W("call_gl"),   RMI_W("call_gl_int"),
    RMI_W("call_vk"),     RMI_W("call_vk_raw"), RMI_W("batch_begin"), RMI_W("batch_gl"),
    RMI_W("batch_vk"),    RMI_W("batch_flush"), RMI_W("batch_result"),
    RMI_W("gl_commands"), RMI_W("vk_commands"), RMI_W("gl_sig"),     RMI_W("vk_sig"),
    RMI_W("api_info"),    RMI_W("read_pixels"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_kernel[] = {
    RMI_V("name"), RMI_V("compiled"), RMI_V("uptime_ms"), RMI_V("ticks"),
    RMI_V("cores"), RMI_V("tasks"),  RMI_V("ram_mb"),
    RMI_W("version"), RMI_W("cpu_vendor"), RMI_W("time"), RMI_W("print"),
    RMI_W("log"),     RMI_W("sleep"),      RMI_W("yield"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_keyboard[] = {
    RMI_V("backend_count"), RMI_V("active_type"), RMI_V("has_key"),
    RMI_V("caps_lock"),     RMI_V("num_lock"),    RMI_V("scroll_lock"),
    RMI_W("get_key"),  RMI_W("key_event"),  RMI_W("pressed"), RMI_W("pressed_mask"), RMI_W("hid_pressed_mask"),
    RMI_W("char"),     RMI_W("set_leds"),   RMI_W("state"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_logger[] = {
    RMI_V("buffer_used"), RMI_V("messages"), RMI_V("dropped"),
    RMI_W("dump"), RMI_W("log"), RMI_W("set_level"), RMI_W("level_name"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_memory[] = {
    RMI_V("page_size"),     RMI_V("total_bytes"),  RMI_V("free_bytes"),
    RMI_V("used_bytes"),    RMI_V("total_pages"),  RMI_V("free_pages"),
    RMI_V("heap_total"),    RMI_V("heap_used"),    RMI_V("heap_mapped"),
    RMI_V("heap_grow_count"),
    RMI_W("alloc"), RMI_W("free"), RMI_W("page_alloc"), RMI_W("page_free"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_mouse[] = {
    RMI_V("x"), RMI_V("y"), RMI_V("wheel"), RMI_V("left"), RMI_V("right"), RMI_V("middle"),
    RMI_W("state"), RMI_W("reset"), RMI_W("take"), RMI_W("type"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_pci[] = {
    RMI_V("count"), RMI_W("devices"), RMI_W("device"), RMI_W("bars"), RMI_W("config_read"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_power[] = {
    RMI_V("can_shutdown"), RMI_V("can_reboot"), RMI_V("s5_slp_typ"),
    RMI_W("shutdown"),     RMI_W("reboot"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_process[] = {
    RMI_V("count"), RMI_V("pid"),
    RMI_W("list"),  RMI_W("info"),  RMI_W("self"), RMI_W("kill"), RMI_W("wait"), RMI_W("wait_try"), RMI_W("exit"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_scheduler[] = {
    RMI_V("tasks"), RMI_V("cores"), RMI_V("ticks"),
    RMI_W("snapshot"), RMI_W("core_info"), RMI_W("yield"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_service[] = {
    RMI_V("count"), RMI_W("list"), RMI_W("state"), RMI_W("start"), RMI_W("stop"), RMI_W("restart"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_storage[] = {
    RMI_V("count"), RMI_W("devices"), RMI_W("info"), RMI_W("read"), RMI_W("write"), RMI_W("flush"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_time[] = {
    RMI_V("uptime_ms"), RMI_V("monotonic_ns"), RMI_V("realtime_ns"),
    RMI_W("date"),  RMI_W("clock"),  RMI_W("sleep_ms"), RMI_W("sleep_ns"),
    RMI_W("yield"), RMI_WA("sleep", "sleep_ms"),
    RMI_W_END,
};

static const struct rmi_script_wrap rmi_wraps_usb[] = {
    RMI_V("device_count"), RMI_W("devices"), RMI_W("device"), RMI_W("rescan"),
    RMI_W_END,
};

static const struct rmi_script_module rmi_script_modules[] = {
    {"audio", rmi_wraps_audio},         {"console", rmi_wraps_console},
    {"display", rmi_wraps_display},     {"fs", rmi_wraps_fs},
    {"gpu", rmi_wraps_gpu},             {"kernel", rmi_wraps_kernel},
    {"keyboard", rmi_wraps_keyboard},   {"logger", rmi_wraps_logger},
    {"memory", rmi_wraps_memory},       {"mouse", rmi_wraps_mouse},
    {"pci", rmi_wraps_pci},             {"power", rmi_wraps_power},
    {"process", rmi_wraps_process},     {"scheduler", rmi_wraps_scheduler},
    {"service", rmi_wraps_service},     {"storage", rmi_wraps_storage},
    {"time", rmi_wraps_time},           {"usb", rmi_wraps_usb},
    {NULL, NULL},
};

/* File open flags of the fs space (the same bits as the C library's unistd.h
 * and the Rust fs module). */
static const struct rmi_script_const rmi_script_consts[] = {
    {"fs", "O_RDONLY", 0},       {"fs", "O_WRONLY", 1},     {"fs", "O_RDWR", 2},
    {"fs", "O_CREAT", 0100},     {"fs", "O_EXCL", 0200},    {"fs", "O_TRUNC", 01000},
    {"fs", "O_APPEND", 02000},   {"fs", "O_DIRECTORY", 0200000},
    {NULL, NULL, 0},
};

#endif /* LUOS_RMI_SCRIPT_WRAPS_H */
