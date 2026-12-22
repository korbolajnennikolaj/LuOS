#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generate bounded LuOS graph ABI from Vulkan-Headers XML and native LP64 C layout.
Usage: gen_vk_graph.py /path/to/Vulkan-Headers
Unsupported forms are not emitted (unions, platform/opaque pointers, callbacks,
complex length expressions, mutable non-pNext struct member pointers).
"""
import pathlib, re, sys, tempfile, subprocess, xml.etree.ElementTree as ET
root=pathlib.Path(__file__).resolve().parents[1]
vh=pathlib.Path(sys.argv[1]); x=ET.parse(vh/'registry/vk.xml')
header=(vh/'include/vulkan/vulkan_core.h').read_text()
uapi=(root/'src/drivers/GPU/mesa_vk_uapi.h').read_text()
sig=(root/'src/drivers/GPU/mesa_sigs.c').read_text()
ids={n:int(i) for n,i in re.findall(r'VK_S_(VK\w+)\s*=\s*(\d+)',uapi)}
sizes={n:int(i) for n,i in re.findall(r'\[VK_S_(VK\w+)\]\s*=\s*\{\s*(\d+),',sig)}
types={e.get('name') or e.findtext('name'):e for e in x.findall('./types/type')}
structs={n:t for n,t in types.items() if t.get('category')=='struct' and n.upper() in ids and re.search(r'typedef struct '+n+r'\s*\{',header)}
scalar={'char','float','double','uint8_t','int8_t','uint16_t','int16_t','uint32_t','int32_t','uint64_t','int64_t','size_t','int'}
def canon(n):
    seen=set()
    while n in types and types[n].get('alias') and n not in seen:
        seen.add(n);n=types[n].get('alias')
    return n
def simple(n):
    n=canon(n)
    t=types.get(n)
    return n in scalar or (t is not None and (t.get('category') in ('handle','bitmask','enum') or (t.get('category')=='basetype' and t.findtext('type') in scalar and '*' not in ''.join(t.itertext()))))
def fields(n):
    t=structs[n];
    if re.search(r'Import.*(?:Fd|Win32|HostPointer|Zircon|Android|Metal|Sci|Screen|Ubuf|AHB)',n): return None
    ms={m.findtext('name'):m for m in t.findall('member') if 'vulkan' in m.get('api','vulkan').split(',')}; out=[]
    for name,m in ms.items():
        ty=canon(m.findtext('type')); text=(m.text or '')+(m.find('type').tail or ''); tail=m.find('name').tail or ''; stars=text.count('*'); le=m.get('len'); opt=m.get('optional','').split(',')[0]=='true'
        if ':' in tail: return None
        if name=='pNext' and ty=='void' and stars==1: out.append((name,'NEXT',None,None,1));continue
        if stars:
            if 'const' not in text: return None
            if ty=='char' and stars==1 and le=='null-terminated': out.append((name,'STR',None,None,opt));continue
            if ty=='char' and stars==2 and le and le.endswith(',null-terminated') and le.split(',')[0] in ms: out.append((name,'STRV',None,le.split(',')[0],opt));continue
            if stars!=1 or (le and (le not in ms or not simple(ms[le].findtext('type')))): return None
            if ty in structs: out.append((name,'STRUCT',ty,le,opt))
            elif simple(ty): out.append((name,'BYTES',ty,le,opt))
            else: return None
        elif ty in structs:
            out.append((name,'INLINE',ty,None,0))
        elif not simple(ty): return None
    return out
fs={n:fields(n) for n in structs}
# Recursively remove parents requiring an unrepresentable type.
while True:
    old=len([n for n in fs if fs[n] is not None])
    for n,f in fs.items():
        if f is not None and any(k in ('STRUCT','INLINE') and fs.get(t) is None for _,k,t,_,_ in f):fs[n]=None
    if old==len([n for n in fs if fs[n] is not None]):break
# Native C compiler determines sizes, offsets and sType constants. Compare every
# generated aggregate against current Mesa ABI size and discard mismatches.
valid=[n for n in fs if fs[n] is not None]
with tempfile.TemporaryDirectory() as d:
    d=pathlib.Path(d); source=['#include <stdio.h>','#include <stddef.h>','#include <vulkan/vulkan_core.h>','int main(void){']
    for n in valid:
        st=next((m.get('values') for m in structs[n].findall('member') if m.findtext('name')=='sType'),None)
        off='offsetof('+n+',sType)' if st else '0'; st=st or '0'
        source.append(f'printf("S {n} %zu %u %zu\\n",sizeof({n}),(unsigned)({st}),{off});')
        for name,k,t,c,o in fs[n]:
            off=f'offsetof({n},{name})'; elem=f'sizeof({t})' if t else '1';cnt=f'offsetof({n},{c})' if c else '0'; cs=f'sizeof((({n}*)0)->{c})' if c else '0'; arr=f'sizeof((({n}*)0)->{name})/sizeof({t})' if k=='INLINE' else '1'
            source.append(f'printf("F {n} {name} %zu %zu %zu %zu %zu\\n",(size_t)({off}),(size_t)({elem}),(size_t)({cnt}),(size_t)({cs}),(size_t)({arr}));')
    source.append('return 0;}'); (d/'s.c').write_text('\n'.join(source)); subprocess.run(['cc','-I'+str(vh/'include'),str(d/'s.c'),'-o',str(d/'s')],check=True)
    info={}; fi={}
    for l in subprocess.check_output([str(d/'s')],text=True).splitlines():
        a=l.split(); (info if a[0]=='S' else fi)[a[1] if a[0]=='S' else (a[1],a[2])]=list(map(int,a[2:] if a[0]=='S' else a[3:]))
valid=set(n for n,v in info.items() if v[0]==sizes.get(n.upper()) and v[2]==0 and v[0]<=4096)
while True:
    new={n for n in valid if all(k not in ('STRUCT','INLINE') or t in valid for _,k,t,_,_ in fs[n]) and all(fi[n,m][3] in (0,4,8) for m,*_ in fs[n])}
    if new==valid:break
    valid=new
valid=sorted(valid,key=lambda n:ids[n.upper()]); print('supported structure schemas:',len(valid))
lines=['/* Generated; do not edit. Khronos Vulkan registry, native LP64 ABI. */','static const struct vg_type vg_types[] = {']; fields_out=[]; edges=[]
for n in valid:
    size,st,_=info[n]; base=len(fields_out)
    for m,k,t,c,o in fs[n]:
        off,elem,co,cs,arr=fi[n,m]; sid=ids[t.upper()] if k in ('STRUCT','INLINE') else 0
        fields_out.append(f'{{{off},{elem},{sid},{co},{arr},VG_{k},{cs},{int(o)}}}')
    ro=int(structs[n].get('returnedonly')=='true'); has_st=int(any(m.findtext('name')=='sType' for m in structs[n].findall('member'))); lines.append(f'{{{ids[n.upper()]},{size},{st},{base},{len(fs[n])},{ro},{has_st}}}, /* {n} */')
    for ext in structs[n].get('structextends','').split(','):
        ext=canon(ext)
        if ext in valid:edges.append((ids[n.upper()],ids[ext.upper()]))
lines+=['};','static const struct vg_field vg_fields[] = {',',\n'.join(fields_out),'};','static const struct vg_edge vg_edges[] = {',',\n'.join('{%d,%d}'%e for e in edges),'};']
# Top-level command schemas: selected registry families with one-node pointers,
# scalar/handle params, and NULL allocator. More command names may be added
# whenever their lifetime/return semantics are reviewed.
commands=['vkCreateInstance','vkCreateDevice','vkCreateBuffer','vkCreateImage','vkAllocateMemory','vkGetPhysicalDeviceFeatures2','vkGetPhysicalDeviceProperties2','vkGetPhysicalDeviceImageFormatProperties2','vkGetBufferMemoryRequirements2','vkGetImageMemoryRequirements2','vkCreateSampler','vkCreateShaderModule','vkCreateCommandPool','vkCreateFence','vkCreateSemaphore']
lines+=['static const struct vg_command vg_commands[] = {']
for n in commands:
    c=next(e for e in x.findall('./commands/command') if e.findtext('proto/name')==n); args=[]; ok=True
    for p in c.findall('param'):
        t=canon(p.findtext('type')); name=p.findtext('name'); txt=(p.text or '')+(p.find('type').tail or ''); stars=txt.count('*'); opt=p.get('optional','').split(',')[0]=='true';le=p.get('len')
        if le or stars>1:ok=False;break
        if stars and t=='VkAllocationCallbacks': args.append('{VG_NULL,0,0}');continue
        if stars and t in valid: args.append('{VG_IN,%d,%d}'%(ids[t.upper()],int(opt)) if 'const' in txt else '{VG_OUT,%d,%d}'%(ids[t.upper()],int(opt)));continue
        if stars and types.get(t) is not None and types[t].get('category')=='handle' and 'const' not in txt: args.append('{VG_OUT_HANDLE,0,0}');continue
        if not stars and simple(t):args.append('{VG_SCALAR,0,0}');continue
        ok=False;break
    if ok:lines.append('{"%s",%d,%d,{%s}},'%(n,len(args),int(c.findtext('proto/type')!='void'),','.join(args)))
lines+=['};','']
(root/'userspace/rmi/libc/include/rmi/vk_graph_schema.h').write_text('\n'.join(lines))
