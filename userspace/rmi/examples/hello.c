// SPDX-License-Identifier: MIT
// Copyright (c) 2026 korbolajnennikolaj

#include <stdio.h>
#include <unistd.h>

int main(int argc, char **argv) {
    printf("hello from RMI, pid %d, argc %d\n", getpid(), argc);
    for (int i = 0; i < argc; i++) printf("  argv[%d] = %s\n", i, argv[i]);
    return 0;
}
