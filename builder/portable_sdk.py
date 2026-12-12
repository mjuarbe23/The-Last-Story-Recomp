"""Private portable SDK staging. No downloading or driver installation."""
from pathlib import Path
import json, shutil, stat
from build_helpers import sha256, fail

TOOLS=('glslangValidator.exe','spirv-val.exe')
# Actual 1.4.309.0 tool imports: Windows/UCRT and Microsoft VC runtime.
# No shaderc, glslang, SPIRV-Tools, Vulkan layers or DXC DLL imports.
OPTIONAL_RUNTIME_DLLS={'msvcp140.dll','vcruntime140.dll','vcruntime140_1.dll'}
AUDITED_SHADER_TOOLS={
    'glslangValidator.exe':'d3ea8947e58bea769904450eb92f4a540853ac84248677203f56ebf3fe253442',
    'spirv-val.exe':'2ee2c3e83fd1666858f5100317a4b099051e96cbe3364486266ab3bd61b972e0',
}

def verify_audited_tools(sdk):
    for name,expected in AUDITED_SHADER_TOOLS.items():
        if sha256(ordinary(sdk/'Bin'/name))!=expected:
            fail('Lean profile requires the audited SDK 1.4.309.0 shader binaries: '+name)
MANIFEST='SDK-LOCAL-MANIFEST.json'

def ordinary(p):
    p=Path(p)
    for x in (p,*p.parents):
        if x.is_symlink() or (x.exists() and getattr(x.lstat(),'st_file_attributes',0)&stat.FILE_ATTRIBUTE_REPARSE_POINT):
            fail('Redirected SDK path: '+str(x))
    return p

def tree_files(root):
    root=ordinary(root)
    if not root.is_dir(): fail('Missing SDK directory: '+str(root))
    files=[]
    for p in root.rglob('*'):
        ordinary(p)
        if p.is_file(): files.append(p)
    return sorted(files)

def bin_files(sdk):
    d=ordinary(sdk/'Bin')
    files=[ordinary(d/name) for name in TOOLS]
    if not all(p.is_file() for p in files): fail('SDK shader tools missing in '+str(d))
    # Keep only VC runtime files if locally supplied; never copy the full SDK Bin.
    files.extend(ordinary(p) for p in sorted(d.iterdir()) if p.name.lower() in OPTIONAL_RUNTIME_DLLS and p.is_file())
    return files

def copy_files(src,dst,files):
    for p in files:
        rel=p.relative_to(src); out=dst/rel
        out.parent.mkdir(parents=True,exist_ok=True)
        shutil.copy2(p,out)
        if sha256(p)!=sha256(out): fail('SDK copy mismatch: '+str(rel))

def manifest(root):
    return {p.relative_to(root).as_posix():sha256(p) for p in tree_files(root) if p!=root/MANIFEST}

def stage_sdk(src,dst):
    src=ordinary(src); dst=ordinary(dst)
    if dst.exists(): fail('SDK output already exists.')
    if not ordinary(src/'Include/vulkan/vulkan.h').is_file(): fail('Vulkan headers missing.')
    files=bin_files(src)+tree_files(src/'Include/vulkan')
    if (src/'Include/vk_video').is_dir(): files+=tree_files(src/'Include/vk_video')
    # Preserve available SDK notices locally; not a redistribution clearance.
    files += [ordinary(p) for p in sorted(src.iterdir()) if p.is_file() and any(s in p.name.lower() for s in ('license','notice','copyright'))]
    for name in ('Licenses','licenses'):
        if (src/name).is_dir():
            files += tree_files(src/name); break
    dst.mkdir(); copy_files(src,dst,files)
    (dst/MANIFEST).write_text(json.dumps(manifest(dst),indent=2)+'\n',encoding='utf-8')
    verify_sdk(dst)

def verify_sdk(sdk):
    expected=json.loads(ordinary(sdk/MANIFEST).read_text(encoding='utf-8'))
    if expected!=manifest(sdk): fail('Bundled SDK inventory/hash mismatch.')
    bin_files(sdk)
    if not ordinary(sdk/'Include/vulkan/vulkan.h').is_file(): fail('Bundled SDK headers missing.')

def stage_runtime_sdk(sdk,dst):
    dst=ordinary(dst)
    if dst.exists(): fail('Runtime shader tool folder already exists.')
    dst.mkdir(parents=True)
    copy_files(sdk,dst,bin_files(sdk))
    return dst/'Bin/glslangValidator.exe'
