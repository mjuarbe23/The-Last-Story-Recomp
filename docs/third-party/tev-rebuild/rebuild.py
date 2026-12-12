#!/usr/bin/env python3
"""Rebuild source-equivalent Vulkan TEV programs with an explicitly supplied SDK.
Creates a new output directory; never modifies the checked-in pack or the game.
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--repository',type=Path,required=True)
    ap.add_argument('--cxx',type=Path,required=True,help='Existing C++17 compiler executable')
    ap.add_argument('--output',type=Path,required=True)
    ap.add_argument('--glslang',type=Path,help='Existing glslangValidator executable; omit for GLSL export only')
    ap.add_argument('--spirv-val',type=Path,help='Existing spirv-val executable; required with --glslang')
    a=ap.parse_args(); root=a.repository.resolve(strict=True); dest=a.output.resolve()
    if bool(a.glslang)!=bool(a.spirv_val): ap.error('Supply both shader tools or neither')
    tools=[x.resolve(strict=True) for x in (a.cxx,a.glslang,a.spirv_val) if x is not None]
    if not all(x.is_file() for x in tools): ap.error('Each supplied tool must be a file')
    if dest==root or root in dest.parents: ap.error('Use an output directory outside the repository')
    dest.mkdir(); rt=root/'source/wiikit/runtime'; exe=dest/('export_tev.exe' if os.name=='nt' else 'export_tev')
    env={k:v for k,v in os.environ.items() if k not in ('TLS_FOG_QUALITY','WIIKIT_SHADERSALT')}
    def run(cmd): subprocess.run([str(x) for x in cmd],check=True,env=env,timeout=120)
    run([tools[0],'-std=c++17','-O1','-I',rt,Path(__file__).with_name('export_tev.cpp'),rt/'gxshader.cpp','-o',exe])
    src=dest/'glsl'; run([exe,src]); files=sorted(src.glob('*.frag'))
    if len(files)!=88 or len(list(src.glob('*.vert')))!=88: raise ValueError('Expected 88 pairs')
    for f in files:
        if f.read_text(encoding='utf8')!=(root/'shaders'/f.name).read_text(encoding='utf8'): raise ValueError('Shipped fragment differs: '+f.name)
    print('PASS: all 88 shipped fragment sources match (normalized line endings)')
    if not a.glslang:return
    old=(rt/'tls_vk_tev_spirv.hpp').read_text(encoding='utf8')
    entries=[tuple(map(int,m)) for m in re.findall(r'^\s*\{(\d+),(\d+),(\d+),(\d+)\},$',old,re.M)]
    oldwords=[int(x,16) for x in re.findall(r'0x([0-9a-fA-F]{8})u',old)]
    if len(entries)!=88: raise ValueError('Bad original pack')
    binaries=dest/'spv'; binaries.mkdir(); same=0; newentries=[]; newwords=[]
    for i,(vo,vc,fo,fc) in enumerate(entries):
        row=[]
        for stage,offset,count in [('vert',vo,vc),('frag',fo,fc)]:
            source=src/f'tev_{i:03}.{stage}'; output=binaries/(source.name+'.spv')
            run([tools[1],'-V','--target-env','vulkan1.0','-S',stage,'-o',output,source]); run([tools[2],'--target-env','vulkan1.0',output])
            b=output.read_bytes()
            if len(b)<20 or len(b)%4: raise ValueError('Malformed SPIR-V')
            w=list(struct.unpack('<'+'I'*(len(b)//4),b)); same+=w==oldwords[offset:offset+count]; row.extend([len(newwords),len(w)]);newwords.extend(w)
        newentries.append(row)
    header=dest/'tls_vk_tev_spirv.hpp'
    with header.open('w',encoding='utf8',newline='\n') as f:
        f.write('#pragma once\n// Rebuilt by docs/third-party/tev-rebuild/rebuild.py\n#include <array>\n#include <cstdint>\nnamespace tls_vk_tev_spirv {\ninline constexpr bool available=true;\nstruct Program { uint32_t vo, vc, fo, fc; };\ninline constexpr std::array<Program,88> programs = {{\n')
        for row in newentries:f.write('    {'+','.join(map(str,row))+'},\n')
        f.write('}};\ninline constexpr std::array<uint32_t,'+str(len(newwords))+'> words = {\n')
        for i in range(0,len(newwords),8):f.write('    '+','.join(f'0x{x:08x}u' for x in newwords[i:i+8])+',\n')
        f.write('};\n} // tls_vk_tev_spirv\n')
    print(f'PASS: 176 modules compiled and validated; {same}/176 byte-identical to the shipped pack')
    print('Separate output only; no runtime or installation files changed.')
    if same!=176: print('NOTE: binary equivalence not established; do not substitute this pack for the validated release.')
if __name__=='__main__': main()
