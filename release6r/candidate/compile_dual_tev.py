#!/usr/bin/env python3
"""Audit the shipped TEV pack for exact single-source equivalence.
No compilation, downloads or system changes. Filename retained for isolated
builder compatibility. Reject any program requiring distinct output values.
"""
import argparse, hashlib, re, struct, subprocess, tempfile, os
from pathlib import Path
from compile_spirv import compiler
ROOT = Path(__file__).resolve().parent
RT = ROOT / 'source/wiikit/runtime'
BASE = RT / 'tls_vk_tev_spirv.hpp'
OUT = RT / 'tls_vk_native_tev_spirv.hpp'

def sha(data): return hashlib.sha256(data).hexdigest()
def read_pack(path):
    text = path.read_text(encoding='utf8')
    entries = [tuple(map(int,m)) for m in re.findall(r'^\s*\{(\d+),(\d+),(\d+),(\d+)\},$', text, re.M)]
    words = [int(x,16) for x in re.findall(r'0x([0-9a-fA-F]{8})u',text)]
    if len(entries)!=88: raise ValueError('Expected 88 shader pairs')
    end=0
    for vo,vc,fo,fc in entries:
        if vo!=end or fo!=vo+vc or min(vc,fc)<5 or fo+fc>len(words): raise ValueError('Invalid shader pack offsets')
        end=fo+fc
    if end!=len(words): raise ValueError('Unexpected trailing shader words')
    return entries,words

def as_bytes(w): return struct.pack('<%dI'%len(w),*w)
def as_words(b):
    if len(b)<20 or len(b)%4: raise ValueError('Invalid SPIR-V size')
    w=list(struct.unpack('<%dI'%(len(b)//4),b))
    if w[0]!=0x07230203 or w[4]!=0: raise ValueError('Invalid SPIR-V header')
    return w

def instructions(w):
    if len(w)<5 or w[0]!=0x07230203: raise ValueError('Invalid SPIR-V module')
    at=5
    while at<len(w):
        n=w[at]>>16; op=w[at]&65535
        if n==0 or at+n>len(w): raise ValueError('Invalid SPIR-V instruction boundaries')
        yield op,w[at+1:at+n]
        at+=n

def string(a): return as_bytes(a).split(b'\0',1)[0].decode('utf8')
def audit_fragment(w, dual):
    names={}; storage={}; deco={}; entries=[]; stores=set()
    for op,a in instructions(w):
        if op==5: names[a[0]]=string(a[1:])
        elif op==59: storage[a[1]]=a[2]
        elif op==71: deco.setdefault(a[0],{})[a[1]]=a[2:]
        elif op==62: stores.add(a[0])
        elif op==15:
            # Entry-point name is NUL-terminated, padded to a word.
            tail=a[2:]; n=next((j+1 for j,x in enumerate(tail) if 0 in struct.pack('<I',x)),None)
            if n is None: raise ValueError('Invalid entry point name')
            entries.append((a[0],string(tail[:n]),set(tail[n:])))
    if len(entries)!=1 or entries[0][:2]!=(4,'main'): raise ValueError('Not a fragment main entry')
    ids={name:k for k,name in names.items() if name in ('o_col','o_blend')}
    if set(ids)!= {'o_col','o_blend'}: raise ValueError('Missing named TEV outputs')
    p,s=ids['o_col'],ids['o_blend']; iface=entries[0][2]
    if storage.get(p)!=3 or deco.get(p,{}).get(30)!=[0] or p not in iface or p not in stores:
        raise ValueError('Invalid primary fragment output')
    if dual:
        if (deco.get(p,{}).get(32,[0])!=[0] or storage.get(s)!=3 or
            deco.get(s,{}).get(30)!=[0] or deco.get(s,{}).get(32)!=[1] or s not in iface or s not in stores):
            raise ValueError('Missing/wrong dual-source fragment output (location=0,index=1)')
    else:
        if storage.get(s)!=6 or s in iface or s not in stores: raise ValueError('Unexpected original pack layout')
    return True

def audit_equivalence(w):
    audit_fragment(w, False)
    ins=list(instructions(w))
    names={a[0]:string(a[1:]) for op,a in ins if op==5}
    p=next(k for k,v in names.items() if v=='o_col')
    s=next(k for k,v in names.items() if v=='o_blend')
    # Inspect pointer operands, not all instruction words: SPIR-V literals
    # may have the same numerical value as an unrelated result ID.
    for op,a in ins:
        if op in (65,66,67,70) and len(a)>2 and a[2] in (p,s):
            raise ValueError('Unexpected output access chain')
        if op in (63,64) and any(x in (p,s) for x in a[:2]):
            raise ValueError('Unexpected output copy')
        if op==61 and a[2]==p: raise ValueError('Unexpected primary output read')
    stores=[(i,a) for i,(op,a) in enumerate(ins) if op==62 and a[0] in (p,s)]
    loads=[(i,a) for i,(op,a) in enumerate(ins) if op==61 and a[2]==s]
    if len(stores)!=2 or len(loads)!=1: raise ValueError('Unexpected output store/load count')
    (i,first),(j,last)=stores; k,load=loads[0]
    if not (i<k<j and first[0]==s and last==[p,load[1]]):
        raise ValueError('Primary and secondary output not identical')
    # Compiler emits straight-line final output assignments in the same block.
    if any(op in (248,249,250,251,252,253,254,255) for op,a in ins[i+1:j]):
        raise ValueError('Control flow between output assignments')
    return True

def main():
    a=argparse.ArgumentParser();a.add_argument('--audit-only',action='store_true');args=a.parse_args()
    entries,words=read_pack(BASE)
    report=['program\tvertex_sha256\tfragment_sha256\tprimary_equals_secondary']
    for i,(vo,vc,fo,fc) in enumerate(entries):
        vert=words[vo:vo+vc]; frag=words[fo:fo+fc]
        audit_equivalence(frag)
        src=(ROOT/'shaders'/f'tev_{i:03}.frag').read_text(encoding='utf8')
        # No destination-alpha override in the recovered source pack either.
        if not re.search(r'o_blend = vec4\(fin\) / 255\.0;\s*o_col = o_blend;\s*}\s*$',src):
            raise ValueError(f'Unexpected output source in shader {i}')
        report.append(f'{i}\t{sha(as_bytes(vert))}\t{sha(as_bytes(frag))}\tPASS')
    if not args.audit_only:
        (ROOT/'Native-TEV-Shader-Audit.tsv').write_text('\n'.join(report)+'\n',encoding='ascii')
    print('PASS: all 88 actual SPIR-V fragment modules have identical blend colors; ordinary source factors are exact.')
if __name__=='__main__': main()
