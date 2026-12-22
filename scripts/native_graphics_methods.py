#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""List the managed graphics RMI namespace entries (distinct from Khronos PFNs)."""
import csv
from collections import Counter
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
SPACES = ROOT / 'src/components/RMI/spaces'
SOURCES = [(SPACES / 'rmi_space_gpu.c', 'gpu', 'gl_surface_')]
SOURCES += [(p, 'gpu', 'vk_surface_') for p in sorted(SPACES.glob('rmi_gpu_vk_*.inc'))]
SOURCES += [(p, None, '') for p in sorted(SPACES.glob('rmi_space_gpu_vk_*.c'))]
SOURCES += [(SPACES / 'rmi_space_gpu_gl_dma.c', None, ''),
            (ROOT / 'src/drivers/GPU/gpu_vk_transfer.c', None, '')]
RE = re.compile(r'RMI_FUNC_DEF\(\s*"([^"]+)"\s*,\s*(RMI_ACCESS_PUBLIC_\w+)\s*,'
                r'\s*\w+\s*,\s*NULL\s*,\s*"([^"]+)"\s*\)', re.S)
rows = {}
for path, service, prefix in SOURCES:
    source = path.read_text().replace(chr(92) + chr(10), " ")
    if service is None:
        service = re.search(r'RMI_SPACE_REGISTER\(\s*(\w+)', source)[1]
    for name, acl, wire in RE.findall(source):
        if not name.startswith(prefix):
            continue
        key = (service, name)
        if key in rows:
            raise ValueError(f'duplicate public entry: {key}')
        rows[key] = (acl, wire, str(path.relative_to(ROOT)))
writer = csv.writer(sys.stdout, delimiter='\t', lineterminator='\n')
writer.writerow(('RMI space', 'public method', 'access declaration', 'wire contract', 'registration source'))
for key in sorted(rows):
    writer.writerow(key + rows[key])
print('Named managed methods (multiplexed opcodes count once; not a Khronos command count):',
      dict(sorted(Counter(k[0] for k in rows).items())), file=sys.stderr)
