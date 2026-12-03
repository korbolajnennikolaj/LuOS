// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <ctype.h>
#include <math.h>

#include "rmi.h"
#include "rmi_sys.h"

static int checks;
static int fails;

static void expect(int cond, const char *what) {
    (void)what;
    checks++;
    if (!cond) fails++;
}

static long sys3(long n, long a, long b, long c) {
    long r;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory");
    return r;
}

rmi_space_t rmi_import(rmi_space_kind_t kind, const char *name) { (void)kind; (void)name; return 0; }
int rmi_call(rmi_space_t sp, const char *fn, const rmi_value_t *a, int n, rmi_value_t *r, int cap, int *nr) {
    (void)sp; (void)fn; (void)a; (void)n; (void)r; (void)cap; (void)nr; return -1;
}
int rmi_get(rmi_space_t sp, const char *name, rmi_value_t *r) { (void)sp; (void)name; (void)r; return -1; }
int rmi_value_set_str(rmi_value_t *v, const char *s) { (void)v; (void)s; return -1; }
int rmi_value_set_bytes(rmi_value_t *v, const void *d, uint32_t l) { (void)v; (void)d; (void)l; return -1; }
void rmi_value_free(rmi_value_t *v) { (void)v; }

void go(void) {
    char buf[512];
    int n = snprintf(buf, sizeof(buf), "hello %d %s %x %X %c %f|%5d|%-5d|%05d|%zu", 42, "world", 255, 255, 'A',
                     3.5, 7, 7, 7, (size_t)123);
    expect(n > 0, "snprintf length");
    expect(strcmp(buf, "hello 42 world ff FF A 3.500000|    7|7    |00007|123") == 0, "snprintf text");

    char small[8];
    int m = snprintf(small, sizeof(small), "%s", "abcdefg");
    expect(m == 7, "snprintf truncated length");
    expect(strcmp(small, "abcdefg") == 0, "snprintf truncated text");

    expect(strcasecmp("Hello", "hello") == 0, "strcasecmp");
    expect(strncasecmp("Hello", "hellx", 4) == 0, "strncasecmp");
    char tok[] = "a,b,,c";
    char *p = strtok(tok, ",");
    int count = 0;
    while (p) { count++; p = strtok(NULL, ","); }
    expect(count == 3, "strtok count");

    expect((int)strtod("3.5", NULL) == 3, "strtod int part");
    expect(fabs(strtod("3.5", NULL) - 3.5) < 1e-9, "strtod value");

    time_t t = 0;
    struct tm *tm = gmtime(&t);
    expect(tm != NULL, "gmtime");
    char date[64];
    size_t dn = strftime(date, sizeof(date), "%Y-%m-%d %H:%M:%S", tm);
    expect(dn == 19 && strcmp(date, "1970-01-01 00:00:00") == 0, "strftime epoch");

    expect(tolower('A') == 'a', "tolower");
    expect(toupper('a') == 'A', "toupper");
    expect(isdigit('7') && !isdigit('a'), "isdigit");

    sys3(1, 1, (long)buf, 0);
    sys3(60, fails ? 1 : 0, 0, 0);
    for (;;) {}
}

__attribute__((naked)) void _start(void) {
    __asm__ volatile("and $-16, %rsp\ncall go\n");
}
