#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
for s in src/components/RMI/rmi_core.c src/components/RMI/rmi_shm.c src/components/RMI/rmi_wire.c src/kernel/proc/mm.c src/kernel/proc/vfs.c tests/shared/host.c; do
    ${CC:-cc} -pthread -std=gnu11 -O1 -g -ffunction-sections -fdata-sections -fsanitize=undefined \
        -fno-sanitize-recover=all -Isrc -iquote include -iquote lib -include tests/shared/host_irq.h \
        -c "$s" -o "$d/$(basename "$s").o"
done
${CC:-cc} -pthread -Wl,--gc-sections -fsanitize=undefined "$d"/*.o -o "$d/test"
"$d/test"
