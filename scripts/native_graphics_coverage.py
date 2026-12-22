#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Inventory of native app-callable Khronos-signature wrappers, not the driver's catalogue.

Pass a directory containing gl.xml, egl.xml and vk.xml. Prints TSV: one line
per distinct desktop GL/EGL/Vulkan command, including extension and promoted
aliases. A real Mesa implementation or private RMI opcode alone never counts
as a public wrapper. Parameter declarations, pointer length expressions and
optional flags come from the registry; they do not prove pointer marshaling.
"""
import argparse
import csv
import hashlib
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET

ROOT=Path(__file__).resolve().parents[1]
def labels(api):
    if api=="gl":
        data=(ROOT/"userspace/rmi/libc/include/rmi/gl_standard_generated.h").read_text()
        return {name:"compat-only bounded wrapper" if "ctx->compatibility" in line else "bounded wrapper"
                for line in data.splitlines() for name in re.findall(r'!strcmp\(name,"(gl\w+)"\)',line)}
    if api=="egl":
        data=(ROOT/"userspace/rmi/libc/rmi_egl_standard.c").read_text()
        return {name:"bounded wrapper" for name in re.findall(r'PROC\((egl\w+)\)',data)}
    return vk_labels()

# Only typed PFN assignments and typed resolver macros in the actual
# vk_dispatch chain count. A private RMI helper that resembles a command
# name, but has no Khronos PFN adapter, is deliberately excluded.
VK_RESOLVERS=(
    ("vk_standard.h","rmi_vk_standard_get_proc"),
    ("vk_query.h","rmi_vk_query_get_proc"),
    ("vk_device_resources.h","rmi_vk_device_resources_get_proc"),
    ("vk_shader_standard.h","rmi_vk_shader_get_proc"),
    ("vk_transfer_standard.h","rmi_vk_transfer_get_proc"),
    ("vk_sync_standard.h","rmi_vk_sync_get_physical_proc"),
    ("vk_sync_standard.h","rmi_vk_sync_get_device_proc"),
    ("vk_pipeline_standard.h","rmi_vk_pipeline_get_proc"),
    ("vk_graphics_standard.h","rmi_vk_graphics_get_proc"),
    ("vk_descriptors.h","rmi_vk_descriptors_get_proc"),
    ("vk_draw_descriptors.h","rmi_vk_draw_descriptors_get_proc"),
)

def resolver_body(data,resolver):
    start=re.search(r"\bPFN_vkVoidFunction\s+"+re.escape(resolver)+r"\s*\([^)]*\)\s*\{",data)
    if not start:raise ValueError("missing typed resolver "+resolver)
    depth=1
    for i in range(start.end(),len(data)):
        if data[i]=="{":depth+=1
        if data[i]=="}":
            depth-=1
            if depth==0:return data[start.end():i]
    raise ValueError("unterminated resolver "+resolver)

def vk_labels():
    headers=ROOT/"userspace/rmi/libc/include/rmi"
    umbrella=(headers/"vk_dispatch.h").read_text()
    out={}
    for file,resolver in VK_RESOLVERS:
        data=(headers/file).read_text()
        body=resolver_body(data,resolver)
        # Query resolver is reached through the standard resolver itself.
        chain=(headers/"vk_standard.h").read_text() if resolver=="rmi_vk_query_get_proc" else umbrella
        if not re.search(r"\b"+re.escape(resolver)+r"\s*\(",chain):
            raise ValueError("resolver not chained by vk_dispatch: "+resolver)
        names=set(re.findall(r"\bPFN_(vk\w+)\s+\w+\s*=",body))-{"vkVoidFunction"}
        macros=re.findall(r"(?m)^\s*#define\s+(\w+)\(\w+\)[^\n]*PFN_vk##\w+",data)
        for macro in macros:
            for line in body.splitlines():
                if line.lstrip().startswith("#"):continue
                names.update("vk"+n for n in re.findall(r"\b"+re.escape(macro)+r"\(([A-Z]\w*)\)",line))
        if not names:raise ValueError("no Khronos PFN assignments found in "+resolver)
        for name in names:
            domain="physical" if name.startswith("vkGetPhysicalDevice") or name=="vkEnumerateDeviceExtensionProperties" else "device"
            if name in out:raise ValueError("duplicate exposed PFN "+name)
            out[name]="managed PFN adapter ("+domain+")"
    return out

def is_api(element,api):
    scope=element.get("api")
    return not scope or api in scope.split(",")

def inventory(path,api):
    root=ET.parse(path).getroot()
    def decl(e):
        return " ".join("".join(e.itertext()).split())
    defs={}
    aliases={}
    for c in root.findall("./commands/command"):
        if not is_api(c,api):continue
        p=c.find("proto")
        if p is None:
            if c.get("alias"):
                aliases[c.get("name")]=c.get("alias")
            continue
        name=p.findtext("name")
        params=[q for q in c.findall("param") if is_api(q,api)]
        ret=decl(p).rsplit(name,1)[0].strip()
        defs[name]=(ret,params)
    domains={}
    def add(child,group):
        for req in child.findall("require"):
            if not is_api(req,api):continue
            for cmd in req.findall("command"):
                if is_api(cmd,api):
                    domains.setdefault(cmd.get("name"),set()).add(group)
    for f in root.findall("feature"):
        if is_api(f,api):add(f,f.get("name"))
    # "glcore" extensions are desktop GL too.
    for e in root.findall("./extensions/extension"):
        support=re.split(r"[|,]",e.get("supported",""))
        if api in support or (api=="gl" and "glcore" in support):
            add(e,e.get("name"))
    supported=labels(api)
    if set(supported)-set(domains):
        raise ValueError(f"{api} wrappers absent from registry: {sorted(set(supported)-set(domains))}")
    for name in sorted(domains):
        base=name
        seen=set()
        while base not in defs:
            if base not in aliases or base in seen:raise ValueError("unresolved "+name)
            seen.add(base);base=aliases[base]
        ret,params=defs[base]
        sig=ret+" "+name+"("+(", ".join(decl(x) for x in params) or "void")+")"
        lengths="; ".join(p.findtext("name")+": "+",".join(k+"="+p.get(k) for k in ("len","altlen","optional") if p.get(k))
                          for p in params if any(p.get(k) for k in ("len","altlen","optional")))
        yield (api,name,supported.get(name,"no public standard wrapper"),sig,lengths,",".join(sorted(domains[name])))
def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory",type=Path)
    args=parser.parse_args()
    w=csv.writer(sys.stdout,delimiter="\t",lineterminator="\n")
    w.writerow(("api","command","public SDK status","official declaration","length/optional metadata","registry groups"))
    for api,file in (("gl","gl.xml"),("egl","egl.xml"),("vulkan","vk.xml")):
        path=args.directory/file;rows=list(inventory(path,api))
        print(f"{api}: {sum(r[2]!='no public standard wrapper' for r in rows)}/{len(rows)} public wrappers, {file} sha256={hashlib.sha256(path.read_bytes()).hexdigest()}",file=sys.stderr)
        w.writerows(rows)
if __name__=="__main__":main()
