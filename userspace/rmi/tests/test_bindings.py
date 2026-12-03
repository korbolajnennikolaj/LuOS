#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 korbolajnennikolaj

import glob
import re
import sys

ROOT = __file__.replace("/userspace/rmi/tests/test_bindings.py", "")
if not ROOT:
    ROOT = "."


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


lua = read(ROOT + "/src/lua/luos_rmi.c")
py = read(ROOT + "/micropython/ports/luos/modrmi.c")
api = read(ROOT + "/src/components/RMI/rmi.h")
internal = read(ROOT + "/src/components/RMI/rmi_internal.h")
proto = read(ROOT + "/src/components/RMI/rmi_proto.h")
doorbell = read(ROOT + "/src/components/RMI/rmi_doorbell.c")

used = set(re.findall(r"\brmi_([A-Za-z0-9_]+)\s*\(", lua + py))
declared = set(re.findall(r"\brmi_([A-Za-z0-9_]+)\s*\(", api))
internal_decl = set(re.findall(r"\brmi_([A-Za-z0-9_]+)\s*\(", internal))
missing = sorted(x for x in used if x not in declared and x not in internal_decl and not x.startswith("py_"))
if missing:
    print("missing RMI API in rmi.h/rmi_internal.h:", missing)
    sys.exit(1)

ops = set(re.findall(r"\bRMI_OP_[A-Z0-9_]+\b", read(ROOT + "/userspace/rmi/libc/rmi_user.c")))
proto_ops = set(re.findall(r"\bRMI_OP_[A-Z0-9_]+\b", proto))
missing_ops = sorted(ops - proto_ops)
if missing_ops:
    print("missing RMI_OP in rmi_proto.h:", missing_ops)
    sys.exit(1)

unhandled = []
for op in sorted(ops):
    if op in ("RMI_OP__MAX",):
        continue
    if op not in doorbell:
        unhandled.append(op)
if unhandled:
    print("RMI ops not handled in rmi_doorbell.c:", unhandled)
    sys.exit(1)

spaces = sorted(glob.glob(ROOT + "/src/components/RMI/spaces/rmi_space_*.c"))
if not spaces:
    print("no RMI spaces found")
    sys.exit(1)
for path in spaces:
    text = read(path)
    if "RMI_SPACE_REGISTER" not in text:
        print("space without RMI_SPACE_REGISTER:", path)
        sys.exit(1)

gpu_core = read(ROOT + "/src/drivers/GPU/gpu_core.h")
vk_sigs = set(re.findall(r"X\([A-Z0-9_]+,\s*(vk[A-Za-z0-9]+)\)", gpu_core))
vk_demo = read(ROOT + "/src/drivers/GPU/gpu_demo_vk.c")
vk_used = set(re.findall(r"\b(vk[A-Z][A-Za-z0-9]+)\b", vk_demo))
vk_used.discard("vkGetMemoryFdKHR")
vk_missing = sorted(vk_used - vk_sigs)
if vk_missing:
    print("missing Vulkan commands:", vk_missing)
    sys.exit(1)

print("bindings: %d API calls, %d ops, %d spaces, %d Vulkan commands: PASS" %
      (len(used), len(ops), len(spaces), len(vk_used)))
