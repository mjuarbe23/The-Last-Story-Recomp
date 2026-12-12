#!/usr/bin/env python3
"""Read-only preservation gate. Any intentional refactor requires review of golden evidence.
This is not a GPU parity test and does not certify effects on Vulkan or D3D12.
"""
import argparse, hashlib, json, re
from pathlib import Path
from apply_thp_guard import apply
from verify_thp_binary import verify_pe_thp_hook
HERE=Path(__file__).resolve().parent

def sha(data): return hashlib.sha256(data).hexdigest()

def verify(source):
    runtime=source/'wiikit/runtime'
    golden=json.loads((HERE/'golden-enhancement-manifest.json').read_text())
    for name,expected in golden['files'].items():
        if sha((runtime/name).read_bytes())!=expected:
            raise ValueError('Golden source changed: '+name+'; review migration before updating gate')
    for name,entry in golden['shaders'].items():
        text=(runtime/entry['file']).read_text()
        matches=re.findall(r'\b'+re.escape(name)+r'\s*=\s*R"\((.*?)\)";',text,re.S)
        if len(matches)!=1 or sha(matches[0].encode())!=entry['sha256']:
            raise ValueError('Golden shader changed: '+name)
    # The SMAA generator has moved into shared source, but its exact GL
    # implementation must still match the preserved original after removing
    # only C++ linkage changes.
    if 'smaa_generation_sha256' in golden:
        shared=(runtime/'tls_graphics_smaa.hpp').read_text()
        block=shared[shared.index('// The exact reference SMAA algorithm'):shared.rindex('}')]
        block=block.replace('inline std::string tls_smaa_source(', 'std::string tls_smaa_source(').replace('inline constexpr const char* TLS_SMAA_', 'const char* TLS_SMAA_')
        if sha(block.encode())!=golden['smaa_generation_sha256']:
            raise ValueError('Original SMAA generator/wrappers changed')
        print('PASS original SMAA generator/wrappers preserved')
    video=(runtime/'video.cpp').read_text()
    for line in golden['hook_lines']:
        if line not in video: raise ValueError('Original enhancement hook changed: '+line)
    print(f"PASS: {len(golden['files'])} exact source files, {len(golden['shaders'])} shader bodies, {len(golden['hook_lines'])} original hook lines")

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--source',type=Path,default=HERE.parent/'source')
    p.add_argument('--recomp',type=Path)
    p.add_argument('--exe',type=Path)
    args=p.parse_args()
    verify(args.source)
    if args.recomp:
        result=apply(args.recomp,args.source,write=False)
        if not result.startswith('THP ShadowGuard PASS: already present at verified post-video-draw position'):
            raise ValueError('THP source marker missing or out of order; original source not changed: '+result)
        print(result)
    else: print('NOT VERIFIED: generated guest THP hook (no --recomp)')
    if args.exe:
        print('PASS: '+verify_pe_thp_hook(args.exe)['proof'])
    else: print('NOT VERIFIED: compiled executable THP hook (no --exe)')
    print('NOT VERIFIED: GPU visual parity or enhancement execution')
if __name__=='__main__':
    try: main()
    except (OSError,ValueError,RuntimeError) as error: raise SystemExit('STOP: '+str(error))
