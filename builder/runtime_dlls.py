"""Stage exact, already-included LLVM-MinGW runtime DLLs beside wiiboot.exe.

No downloads, PATH modifications, elevation, or replacement of existing DLLs.
The original v0.1.0 kit's verified manifests pin these three x64 binaries.
"""
from pathlib import Path
import hashlib, os, stat, struct, tempfile

RUNTIME_HASHES = {
    'libc++.dll': '952b41b1370ddb5e7299cc9fcefce2ad8c2021409948b057ec4d903c03760b6c',
    'libunwind.dll': '8d9f60801f50c0a6cb7beb7fd2e121f98bf39ebe40e6c7e07a8a39fccb817c03',
    'libwinpthread-1.dll': '849d176464140e0705bd4fdec6974a1d6efeba20efebc13a364c58b7bf0ba594',
}

def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()

def ordinary(path):
    p=Path(path)
    for parent in (p,*p.parents):
        if parent.is_symlink(): raise RuntimeError('Symbolic link refused: '+str(parent))
        if parent.exists() and getattr(parent.lstat(),'st_file_attributes',0)&stat.FILE_ATTRIBUTE_REPARSE_POINT:
            raise RuntimeError('Redirected path refused: '+str(parent))
    return p

def pe_x64_dll(data):
    if len(data)<64 or data[:2]!=b'MZ':return False
    offset=struct.unpack_from('<I',data,0x3c)[0]
    if offset+24>len(data) or data[offset:offset+4]!=b'PE\0\0':return False
    machine=struct.unpack_from('<H',data,offset+4)[0]
    flags=struct.unpack_from('<H',data,offset+22)[0]
    return machine==0x8664 and bool(flags&0x2000)

def copy_runtime_dlls(clang_bin, runtime_dirs):
    clang_bin=ordinary(clang_bin)
    files={}
    for name,expected in RUNTIME_HASHES.items():
        source=ordinary(clang_bin/name)
        data=source.read_bytes()
        if hashlib.sha256(data).hexdigest()!=expected or not pe_x64_dll(data):
            raise RuntimeError('Runtime DLL does not match the original x64 kit: '+str(source))
        files[name]=data
    plan=[]
    for target_dir in runtime_dirs:
        target_dir=ordinary(target_dir)
        if not ordinary(target_dir/'wiiboot.exe').is_file():raise RuntimeError('No existing wiiboot.exe in '+str(target_dir))
        for name,expected in RUNTIME_HASHES.items():
            target=ordinary(target_dir/name)
            if target.exists():
                if not target.is_file() or digest(target)!=expected:
                    raise RuntimeError('Existing different DLL preserved; repair halted: '+str(target))
            else:plan.append((target,files[name]))
    # Validate every source and destination before touching either runtime.
    created=[]
    try:
        for target,data in plan:
            with tempfile.NamedTemporaryFile(dir=target.parent,prefix='.tls-runtime-',delete=False) as f:
                temp=Path(f.name)
                try:f.write(data);f.flush();os.fsync(f.fileno())
                except BaseException:temp.unlink(missing_ok=True);raise
            try:
                if os.name=='nt':os.rename(temp,target) # Windows refuses an existing destination
                else:os.link(temp,target) # exclusive publication on host tests
                created.append(target)
            finally:temp.unlink(missing_ok=True)
            if digest(target)!=RUNTIME_HASHES[target.name]:raise RuntimeError('Runtime DLL copy verification failed: '+str(target))
    except BaseException:
        for f in reversed(created):f.unlink(missing_ok=True)
        raise
    return created
