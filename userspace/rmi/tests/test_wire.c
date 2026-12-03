// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include "components/RMI/rmi.h"
#include "components/RMI/rmi_proto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void *kmalloc(size_t n) { return malloc(n ? n : 1); }
void kfree(void *p) { free(p); }
void *krealloc(void *p, size_t n) { return realloc(p, n ? n : 1); }

static int checks;
static int fails;

static void expect(int cond, const char *what) {
    checks++;
    if (!cond) {
        fails++;
        printf("FAIL: %s\n", what);
    }
}

int main(void) {
    rmi_value_t a;
    char buf[256];

    expect(rmi_value_parse("42", RMI_INT, &a) == RMI_OK, "parse int");
    expect(a.type == RMI_INT && a.u.i == 42, "int value");
    expect(rmi_value_format(&a, buf, sizeof(buf)) == RMI_OK, "format int");
    expect(strcmp(buf, "42") == 0, "int text");
    rmi_value_free(&a);

    expect(rmi_value_parse("3.5", RMI_FLOAT, &a) == RMI_OK, "parse float");
    expect(a.type == RMI_FLOAT && a.u.f == 3.5, "float value");
    rmi_value_free(&a);

    expect(rmi_value_parse("true", RMI_BOOL, &a) == RMI_OK, "parse bool");
    expect(a.type == RMI_BOOL && a.u.i == 1, "bool value");
    rmi_value_free(&a);

    expect(rmi_value_parse("\"hello\"", RMI_STR, &a) == RMI_OK, "parse str");
    expect(a.type == RMI_STR && strcmp(a.u.s, "hello") == 0, "str value");
    rmi_value_free(&a);

    rmi_value_t vals[6];
    memset(vals, 0, sizeof(vals));
    vals[0].type = RMI_INT;
    vals[0].u.i = -7;
    vals[1].type = RMI_FLOAT;
    vals[1].u.f = 2.25;
    vals[2].type = RMI_STR;
    vals[2].u.s = "abc";
    vals[3].type = RMI_BYTES;
    vals[3].u.b.data = (const uint8_t *)"xy";
    vals[3].u.b.len = 2;
    vals[4].type = RMI_BOOL;
    vals[4].u.i = 0;
    vals[5].type = RMI_NIL;

    int size = rmi_wire_size(vals, 6);
    expect(size > 0, "wire size");
    uint8_t *wire = malloc((size_t)size);
    int n = rmi_wire_encode(wire, (uint32_t)size, vals, 6);
    expect(n == size, "wire encode length");
    rmi_value_t out[6];
    int dec = 0;
    int r = rmi_wire_decode(wire, (uint32_t)n, out, 6, &dec);
    expect(r == RMI_OK && dec == 6, "wire decode");
    expect(out[0].type == RMI_INT && out[0].u.i == -7, "decode int");
    expect(out[1].type == RMI_FLOAT && out[1].u.f == 2.25, "decode float");
    expect(out[2].type == RMI_STR && strcmp(out[2].u.s, "abc") == 0, "decode str");
    expect(out[3].type == RMI_BYTES && out[3].u.b.len == 2 && out[3].u.b.data[0] == 'x', "decode bytes");
    expect(out[4].type == RMI_BOOL && out[4].u.i == 0, "decode bool");
    expect(out[5].type == RMI_NIL, "decode nil");
    for (int i = 0; i < dec; i++) rmi_value_free(&out[i]);
    free(wire);

    expect(strcmp(rmi_type_name(RMI_INT), "int") == 0, "type name");
    expect(rmi_value_type_from_name("bytes") == RMI_BYTES, "type from name");
    expect(strcmp(rmi_version(), "RMI 1.0 (LuOS 0.11.7)") == 0, "version");

    printf("RMI wire: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
