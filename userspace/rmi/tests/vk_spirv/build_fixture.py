#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compile the two application shaders into the freestanding test executable."""
import os
from pathlib import Path
import struct
import subprocess
import tempfile

root=Path(__file__).resolve().parent
head=["/* SPDX-License-Identifier: MIT; generated from material.vert and material.frag */",
      "#include <stdint.h>"]
with tempfile.TemporaryDirectory() as d:
    for stage in ("vert","frag"):
        out=Path(d)/stage
        subprocess.run([os.environ.get("GLSLANG","glslangValidator"),"-V","--target-env","vulkan1.0",
                        "-o",str(out),str(root/("material."+stage))],check=True)
        words=list(struct.iter_unpack("<I",out.read_bytes()))
        head.append("static const uint32_t material_"+stage+"[]={")
        head.extend("    "+",".join("0x%08xu"%x[0] for x in words[i:i+8])+"," for i in range(0,len(words),8))
        head.append("};")
(root/"material.h").write_text("\n".join(head)+"\n")

for fixture in ("uniform","uniform_two","uniform_mixed","color"):
    with tempfile.TemporaryDirectory() as d:
        out=Path(d)/"fixture.spv"
        subprocess.run([os.environ.get("GLSLANG","glslangValidator"),"-V","--target-env","vulkan1.0",
                        "-o",str(out),str(root/(fixture+".frag"))],check=True)
        words=list(struct.iter_unpack("<I",out.read_bytes()))
        head=["/* SPDX-License-Identifier: MIT; generated from "+fixture+".frag */","#include <stdint.h>",
              "static const uint32_t "+fixture+"_frag[]={"]
        head.extend("    "+",".join("0x%08xu"%x[0] for x in words[i:i+8])+"," for i in range(0,len(words),8))
        head.append("};")
        (root/(fixture+".h")).write_text("\n".join(head)+"\n")
