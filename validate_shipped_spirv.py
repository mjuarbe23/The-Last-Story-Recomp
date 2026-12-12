#!/usr/bin/env python3
"""Validate the existing compiled TEV pack with the local SDK, without changing it."""
from pathlib import Path
import argparse, subprocess, tempfile
from compile_dual_tev import BASE, read_pack, instructions, as_bytes, audit_equivalence
from compile_spirv import compiler

def modules():
    entries,words=read_pack(BASE)
    for i,(vo,vc,fo,fc) in enumerate(entries):
        for stage,code,off,count in [('vert',0,vo,vc),('frag',4,fo,fc)]:
            module=words[off:off+count]
            ins=list(instructions(module))
            if module[4]!=0 or not any(op==15 and a[0]==code for op,a in ins):raise ValueError(f'Wrong SPIR-V stage: {i}.{stage}')
            if stage=='frag':audit_equivalence(module)
            yield f'{i:03}.{stage}',as_bytes(module)

def validate(validator=None):
    count=0
    with tempfile.TemporaryDirectory() as tmp:
        for name,data in modules():
            if validator is not None:
                p=Path(tmp)/(name+'.spv');p.write_bytes(data)
                subprocess.run([str(validator),'--target-env','vulkan1.0',str(p)],check=True,timeout=30)
            count+=1
    if count!=176:raise ValueError('Unexpected TEV module count')
    print(f'PASS: {count} shipped SPIR-V modules '+('SDK-validated' if validator else 'structurally audited only (no SDK validation)'))

if __name__=='__main__':
    a=argparse.ArgumentParser();a.add_argument('--audit-only',action='store_true');args=a.parse_args()
    if args.audit_only: validate()
    else:
        exe=compiler()
        if exe is None:raise SystemExit('Existing SDK compiler missing; no installation attempted')
        val=exe.with_name('spirv-val.exe' if exe.suffix.lower()=='.exe' else 'spirv-val')
        if not val.is_file():raise SystemExit('Existing SDK spirv-val missing; validation cannot proceed')
        validate(val)
